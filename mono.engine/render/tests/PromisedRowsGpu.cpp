// A view whose caller promises its rows draws what one without a promise does.

#include "RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/render/presentation/WrittenRows.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/testing/CountedWork.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <capture/SceneRowWatch.hpp>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <random>
#include <span>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.promisedrowsgpu")
TEST_DEPENDS("engine.render.fixtures")

using namespace engine;

namespace {
	const core::Name LATE("promised-rows.late");

	// A wall of boxes before the eye and as many again behind it. Some are see-through, some
	// want a mesh that is not there yet. No two are in one place, where only their order in the
	// list, which nobody promises, says which one is seen.
	std::vector<scene::DrawInstance> Boxes(size_t count, float depth) {
		std::vector<scene::DrawInstance> rows(count);
		for (size_t at = 0; at < count; at++) {
			scene::DrawInstance &row = rows[at];
			row.Source = at + 1;
			row.Frame.Position = {
				static_cast<float>(at % 300) - 150.0f,
				static_cast<float>(at / 300 % 60) - 30.0f,
				(at % 2 == 0 ? 1.0f : -1.0f) * (depth - 3.0f * static_cast<float>(at / 18'000))
			};
			row.HalfExtent = {0.35f, 0.4f, 0.3f};
			row.Tint = {static_cast<float>(at % 7) / 7.0f, static_cast<float>(at % 11) / 11.0f, 0.6f};
			row.Transparency = at % 13 == 0 ? 0.5f : 0.0f;
			if (at % 17 == 0) row.Mesh = LATE;
		}
		// The first box behind the eye has a second part before it, far down the list.
		rows.back().Source = 2;
		rows.back().Variant = 1;
		rows.back().Frame.Position = {0.0f, 0.0f, depth + 1.0f};
		return rows;
	}
}

TEST_CASE("a promised draw list gives the same pictures through every change", "[render][gpu][promised][.]") {
	const render::SceneTarget target{192, 192};
	render::test::FixtureDevice fixture;
	fixture.Initialise();

	struct Shot {
		std::vector<std::byte> Picture;
		render::VisibilitySnapshot Seen;
	};
	const auto course = [&](size_t count, bool promised) {
		std::vector<scene::DrawInstance> wall = Boxes(count, -30.0f);
		std::vector<scene::DrawInstance> other = Boxes(count, -45.0f);
		std::vector<uint32_t> hidden;
		// One number for each state of either list, as `DrawList::RowsRevision` gives them.
		uint64_t last = 0;
		uint64_t wallRevision = ++last, otherRevision = ++last;
		render::WrittenRows written;
		std::array<std::vector<scene::DrawInstance>, 2> buffers;
		std::array<uint64_t, 2> held{};
		// Says that only these rows of the wall were written since its last revision.
		const auto tell = [&](std::initializer_list<uint32_t> rows) {
			written = {};
			written.From = wallRevision;
			written.To = wallRevision = ++last;
			for (const uint32_t row : rows)
				written.Add(row);
		};
		std::vector<Shot> shots;
		const auto shoot = [&](const std::vector<scene::DrawInstance> &rows,
							   uint64_t revision,
							   float turn,
							   core::Vector3 eye = {}) {
			render::View view;
			view.Target = &target;
			view.World = 979;
			view.WorldName = core::Name("promised-rows");
			// Each revision lies in the other of two buffers, as a client's do.
			std::vector<scene::DrawInstance> &buffer = buffers[revision % 2];
			if (std::exchange(held[revision % 2], revision) != revision) buffer = rows;
			view.Instances = buffer;
			view.InstanceRevision = promised ? revision : 0;
			view.Written = &written;
			view.EyeHiddenRows = hidden;
			view.Camera.FarPlane = 500;
			view.CameraFrame = core::CFrame::FromAxisAngle({0, 1, 0}, turn);
			view.CameraFrame.Position = eye;
			view.OverrideLighting = true;
			view.Lighting.Ambient = {1, 1, 1};
			render::OverlayImage overlay;
			REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
			auto shot = render::test::CaptureResource(
				fixture.Render,
				core::Name("composed-image"),
				view.Slot,
				target.Width,
				target.Height,
				render::test::ImageFormat::Bgra8Unorm
			);
			shots.push_back({std::move(shot.Bytes), fixture.Render.Visibility()});
		};
		const auto twice = [&](float turn) {
			shoot(wall, wallRevision, turn);
			shoot(wall, wallRevision, turn);
		};
		twice(0.0f);
		twice(0.4f);
		// See-through boxes are ordered anew for an eye that moves past them.
		shoot(wall, wallRevision, 0.0f, {20.0f, 5.0f, -4.0f});

		// The mesh arrives with no row changed, goes, and comes back.
		REQUIRE(fixture.Render.AddMesh(LATE, assets::MakeBuiltin(assets::BuiltinMesh::Sphere)));
		twice(0.0f);
		REQUIRE(fixture.Render.DropMesh(LATE));
		twice(0.0f);
		hidden = {0, 2, 15'150, 15'152, 15'154};
		twice(0.0f);
		hidden = {15'148, 15'150};
		twice(0.0f);
		REQUIRE(fixture.Render.AddMesh(LATE, assets::MakeBuiltin(assets::BuiltinMesh::Sphere)));
		twice(0.0f);
		hidden.clear();

		// A row that moves, one that turns see-through and one that changes its mesh.
		wall[15'150].Frame.Position.Z += 12.0f;
		wallRevision = ++last;
		twice(0.0f);
		wall[15'152].Transparency = 0.6f;
		wall[15'156].Mesh = LATE;
		wallRevision = ++last;
		twice(0.0f);

		// The same told by row, one after the other: moves, a look, glass and a mesh. Then one
		// whose mesh is gone, and moves in a list that such rows were left out of.
		const auto step = [&](float along) {
			wall[15'158].Frame.Position.Z = along;
			wall[15'160].Frame.Position.X += 1.0f;
			tell({15'160, 15'158});
			twice(0.0f);
		};
		step(-16.0f);
		step(-14.0f);
		wall[15'158].SpecularFactor = 0.3f;
		wall[15'154].Transparency = 0.7f;
		tell({15'154, 15'158});
		twice(0.0f);
		wall[15'154].Transparency = 0.0f;
		wall[15'158].Mesh = core::Name("promised-rows.never");
		tell({15'158, 15'154});
		twice(0.0f);
		step(-12.0f);
		wall[15'158].Mesh = {};
		tell({15'158});
		twice(0.0f);
		REQUIRE(fixture.Render.DropMesh(LATE));
		step(-15.0f);
		step(-10.0f);
		REQUIRE(fixture.Render.AddMesh(LATE, assets::MakeBuiltin(assets::BuiltinMesh::Sphere)));
		step(-13.0f);
		// One that goes with the distance by itself.
		wall[15'158].LodHideDistance = 5.0f;
		tell({15'158});
		twice(0.0f);
		wall[15'158].LodHideDistance = 0.0f;
		tell({15'158});
		twice(0.0f);

		// Most of them move at once, and nobody lists which. A look, glass and a mesh are
		// written among them, and see-through boxes pass others.
		const auto drift = [&](float along, std::initializer_list<uint32_t> rows) {
			for (size_t at = 0; at < wall.size(); at++) {
				if (at % 5 == 0) continue;
				wall[at].Frame.Position.X += along;
				wall[at].Frame.Position.Z += at % 26 == 0 ? along * 9.0f : 0.0f;
			}
			tell(rows);
			written.Moved = true;
			twice(0.0f);
		};
		drift(0.4f, {});
		drift(0.3f, {});
		wall[15'158].SpecularFactor = 0.8f;
		wall[15'154].Transparency = 0.7f;
		wall[15'156].Mesh = {};
		drift(-0.5f, {15'154, 15'156, 15'158});
		drift(0.2f, {});
		drift(-0.3f, {});
		// One is painted by itself in between.
		wall[15'158].Tint = {1.0f, 0.1f, 0.1f};
		tell({15'158});
		twice(0.0f);
		drift(0.1f, {});
		shoot(wall, wallRevision, 0.0f, {20.0f, 5.0f, -4.0f});
		drift(-0.2f, {});

		// Boxes that go with the distance, measured from each eye anew.
		for (size_t at = 0; at < wall.size(); at += 6)
			if (at != 15'150) wall[at].LodHideDistance = 32.0f;
		wallRevision = ++last;
		twice(0.0f);
		shoot(wall, wallRevision, 0.0f, {0.0f, 0.0f, 12.0f});
		// They stand evenly about -3, so as many are left from either side, but not the same.
		shoot(wall, wallRevision, 0.0f, {-18.0f, 0.0f, 0.0f});
		shoot(wall, wallRevision, 0.0f, {12.0f, 0.0f, 0.0f});
		// Rows that are told of behind some that went: moves, then one with a distance that
		// takes another colour, goes over its distance and comes back, and one that is gone.
		step(-17.0f);
		step(-15.0f);
		const auto tellOne = [&](uint32_t row) {
			tell({row});
			twice(0.0f);
		};
		wall[9'150].Tint = {1.0f, 0.1f, 0.1f};
		tellOne(9'150);
		wall[9'150].Frame.Position.Z = -33.0f;
		tellOne(9'150);
		step(-14.0f);
		wall[9'150].Frame.Position.Z = -20.0f;
		tellOne(9'150);
		wall[15'156].Tint = {0.1f, 1.0f, 0.1f};
		tellOne(15'156);
		wall[15'156].LodHideDistance = 0.0f;
		tellOne(15'156);
		// An eye that moves so little that no box goes or comes, then one that does more.
		shoot(wall, wallRevision, 0.0f, {0.001f, 0.0f, 0.0f});
		shoot(wall, wallRevision, 0.0f, {6.0f, 0.0f, 0.0f});
		step(-18.0f);
		for (scene::DrawInstance &row : wall)
			row.LodHideDistance = 0.0f;
		wallRevision = ++last;
		twice(0.0f);

		// Another list in between, which has as many rows. All of them differ, and then the
		// renderer rests from comparing.
		shoot(other, otherRevision, 0.0f);
		shoot(wall, wallRevision, 0.0f);
		shoot(other, otherRevision, 0.0f);

		// Half of the rows go, and then all.
		wall.resize(count / 4);
		wallRevision = ++last;
		twice(0.0f);
		wall.clear();
		wallRevision = ++last;
		twice(0.0f);
		REQUIRE(fixture.Render.DropMesh(LATE));
		return shots;
	};
	// Under and over the length whose rows the renderer keeps to compare.
	for (const size_t count : {size_t{20'000}, render::SceneRowWatch::MAXIMUM_ROWS + 4000}) {
		const auto plain = course(count, false);
		const auto promised = course(count, true);
		REQUIRE(plain.size() == promised.size());
		size_t different = 0;
		for (size_t at = 0; at < plain.size(); at++) {
			INFO(count << " rows, picture " << at);
			CHECK(plain[at].Picture == promised[at].Picture);
			if (at > 0) different += plain[at].Picture != plain[at - 1].Picture ? 1 : 0;
			const auto &left = plain[at].Seen.Observations, &right = promised[at].Seen.Observations;
			CHECK(plain[at].Seen.Dropped == promised[at].Seen.Dropped);
			CHECK(std::ranges::equal(left, right, [](const auto &one, const auto &other) {
				return one.World == other.World && one.Entity == other.Entity && one.State == other.State &&
					   one.Cause == other.Cause;
			}));
		}
		// What is behind the eye is told as such, but for the one with a part before it.
		size_t behind = 0, submitted = 0;
		for (const render::VisibilityObservation &seen : promised[1].Seen.Observations) {
			if (seen.Entity % 2 != 0)
				submitted += seen.State == render::VisibilityState::SubmittedOpaqueOrMasked ? 1 : 0;
			else if (seen.Entity == 2)
				CHECK(seen.State == render::VisibilityState::SubmittedOpaqueOrMasked);
			else
				behind += seen.State == render::VisibilityState::FrustumCulled ? 1 : 0;
		}
		CHECK(submitted > 50);
		CHECK(behind > 1900);
		// Pictures that never change would agree about nothing.
		CHECK(different >= 33);
	}
}

TEST_CASE(
	"rows that come, go, fade and stop to cast are packed alone and seen as in a new list",
	"[render][gpu][promised][.]"
) {
	const render::SceneTarget target{192, 192};
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	REQUIRE(fixture.Render.AddMesh(LATE, assets::MakeBuiltin(assets::BuiltinMesh::Sphere)));
	constexpr size_t COUNT = 12'000;
	const std::vector<scene::DrawInstance> other = Boxes(9'000, -45.0f);
	uint64_t revision = 0;
	render::WrittenRows written;
	const auto shoot = [&](const std::vector<scene::DrawInstance> &rows) {
		render::View view;
		view.Target = &target;
		view.World = 991;
		view.WorldName = core::Name("joined-rows");
		view.Instances = rows;
		view.InstanceRevision = ++revision;
		view.Written = &written;
		view.Camera.FarPlane = 500;
		view.OverrideLighting = true;
		view.Lighting.Direct = {1.6f, 1.5f, 1.3f};
		view.Lighting.Direction = core::Vector3{0.3f, -0.4f, -0.8f}.Unit();
		view.Lighting.Ambient = {0.2f, 0.22f, 0.26f};
		render::OverlayImage overlay;
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
		return render::test::CaptureResource(
				   fixture.Render,
				   core::Name("composed-image"),
				   view.Slot,
				   target.Width,
				   target.Height,
				   render::test::ImageFormat::Bgra8Unorm
		)
			.Bytes;
	};
	constexpr int STEPS = 40;
	const auto course = [&](bool afresh) {
		std::mt19937 random(20270101);
		std::vector<scene::DrawInstance> wall = Boxes(COUNT, -30.0f);
		// Something for the shadows to fall on.
		wall[1].Frame.Position = {0.0f, 0.0f, -40.0f};
		wall[1].HalfExtent = {150.0f, 60.0f, 1.0f};
		wall[1].Mesh = {};
		uint64_t source = COUNT + 1;
		written = {};
		(void)shoot(wall);
		(void)shoot(wall);
		std::vector<std::vector<std::byte>> shots;
		for (int step = 0; step < STEPS; step++) {
			written = {};
			written.Had = uint32_t(wall.size());
			written.Replaced = step % 4 != 3;
			// Mostly boxes before the eye, so that the pictures tell of them.
			const auto any = [&] {
				const uint32_t row = 6'000 + uint32_t(random() % 3'000);
				return std::max(2u, std::min(row, uint32_t(wall.size() - 1)));
			};
			const uint32_t edits = step % 5 == 0 ? 40 : 1 + uint32_t(random() % 4);
			for (uint32_t edit = 0; edit < edits; edit++) {
				const uint32_t row = any();
				written.Add(row);
				if (written.Replaced && edit % 2 == 0) {
					// As a list of the world does it: the last one fills the gap.
					wall[row] = wall.back();
					wall.pop_back();
				} else if (written.Replaced && random() % 2 == 0) {
					written.Add(uint32_t(wall.size()));
					wall.push_back(wall[row]);
					wall.back().Source = source++;
					wall.back().Frame.Position = {
						float(random() % 24) - 12.0f, float(random() % 24) - 12.0f, -26.0f
					};
				} else if (const uint32_t kind = random() % 4; kind == 0)
					wall[row].Transparency = wall[row].Transparency > 0.0f ? 0.0f : 0.5f;
				else if (kind == 1)
					wall[row].CastShadow = !wall[row].CastShadow;
				else if (kind == 2)
					wall[row].Mesh = wall[row].Mesh.IsValid() ? core::Name() : LATE;
				else
					wall[row].Tint = {1.0f, 0.1f, 0.1f};
			}
			if (afresh) (void)shoot(other);
			written.From = afresh ? 0 : revision;
			written.To = revision + 1;
			auto work = engine::testing::CountWork([&] { shots.push_back(shoot(wall)); });
			if (afresh) {
				CHECK(work["render.instances.rows.probe"].Visited == wall.size());
				continue;
			}
			// Each of them gives its place in up to four runs to another one.
			CHECK(work["render.instances.rows.probe"].Visited == 0);
			CHECK(work["render.instances.rows.follow"].Visited <= 2 * edits);
			CHECK(work["render.scene.order"].Hits == 0);
			CHECK(work["render.instances.slots.write"].Changed <= 14 * edits);
		}
		return shots;
	};
	const auto kept = course(false);
	const auto fresh = course(true);
	size_t different = 0;
	for (size_t at = 0; at < kept.size(); at++) {
		INFO("step " << at);
		CHECK((kept[at] == fresh[at]));
		different += at > 0 && kept[at] != kept[at - 1] ? 1 : 0;
	}
	CHECK(different > STEPS / 3);
	REQUIRE(fixture.Render.DropMesh(LATE));
}

TEST_CASE("an eye that flies on sees what one that starts there sees", "[render][gpu][promised][flight][.]") {
	const render::SceneTarget target{192, 192};
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	// See-through boxes among solid ones of several looks, so that the eye changes both the
	// order of the blended rows and which neighbours of the solid ones are culled.
	std::vector<scene::DrawInstance> wall = Boxes(12'000, -30.0f);
	for (size_t at = 0; at < wall.size(); at++) {
		wall[at].Mesh = {};
		wall[at].SpecularFactor = 0.25f * static_cast<float>(at / 5 % 4);
	}
	const std::vector<scene::DrawInstance> other = Boxes(9'000, -45.0f);
	// One that has levels for a while and one that has bones, in the way of the last steps.
	const size_t levelled = 6'010, boned = 6'012;
	const core::Name BENT("promised-rows.bent");
	assets::MeshData bent = assets::MakeBuiltin(assets::BuiltinMesh::Sphere);
	bent.JointCount = 1;
	for (assets::MeshVertex &vertex : bent.Vertices)
		vertex.Weights[0] = 65535;
	const std::array<core::CFrame, 1> pose{core::CFrame({0.0f, 2.0f, 0.0f})};
	const auto prepare = [&](render::test::FixtureDevice &device) {
		REQUIRE(device.Render.AddMesh(BENT, bent));
		REQUIRE(device.Render.AddMesh(LATE, assets::MakeBuiltin(assets::BuiltinMesh::Sphere)));
	};
	prepare(fixture);

	const auto shootOn = [&](render::test::FixtureDevice &device,
							 const std::vector<scene::DrawInstance> &rows,
							 uint64_t revision,
							 core::Vector3 eye) {
		render::View view;
		view.Target = &target;
		view.World = 983;
		view.WorldName = core::Name("flown-rows");
		view.Instances = rows;
		view.InstanceRevision = revision;
		view.JointFrames = pose;
		view.Camera.FarPlane = 500;
		view.CameraFrame.Position = eye;
		view.OverrideLighting = true;
		view.Lighting.Ambient = {1, 1, 1};
		render::OverlayImage overlay;
		const render::FrameResult drawn = device.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(drawn.Submitted);
		auto shot = render::test::CaptureResource(
			device.Render,
			core::Name("composed-image"),
			view.Slot,
			target.Width,
			target.Height,
			render::test::ImageFormat::Bgra8Unorm
		);
		return std::pair{std::move(shot.Bytes), drawn.DrawCalls};
	};
	const auto shoot = [&](const std::vector<scene::DrawInstance> &rows, uint64_t which, core::Vector3 eye) {
		return shootOn(fixture, rows, which, eye);
	};
	const auto eyeAt = [](int step) {
		const float way = static_cast<float>(step);
		// Slower once it is before the two rows of the last steps.
		const float along = 14.0f * std::min(way, 8.0f) + 2.0f * std::max(way - 8.0f, 0.0f);
		return core::Vector3{along - 50.0f, 3.0f * std::min(way, 5.0f) - 9.0f, -4.0f - way};
	};

	uint64_t revision = 1;
	std::vector<scene::DrawInstance> passedOn;
	const auto course = [&](bool afresh) {
		std::vector<std::pair<std::vector<std::byte>, uint32_t>> shots;
		for (int step = 0; step < 12; step++) {
			// Another list in the same picture has every row of the wall packed anew.
			if (afresh) shoot(other, 1'000'000 + ++revision, {});
			// Two rows change on the way, one solid and one see-through.
			const bool changed = step >= 4;
			wall[6'002].SpecularFactor = changed ? 0.9f : 0.5f;
			wall[6'006].Transparency = changed ? 0.3f : 0.0f;
			for (const size_t row : {levelled, boned}) {
				wall[row].Frame.Position = {row == boned ? 69.0f : 62.0f, 8.0f, -24.0f};
				wall[row].HalfExtent = {2.5f, 2.5f, 2.5f};
				wall[row].Transparency = 0.0f;
			}
			// The levels go from one row to the other, and then both have none.
			for (const auto &[row, when] : {std::pair{levelled, 8}, std::pair{boned, 9}}) {
				const bool levels = step == when;
				wall[row].LodStrategyMode = levels ? scene::LodStrategy::Authored : scene::LodStrategy::None;
				wall[row].LodLevels = levels ? 2 : 0;
				wall[row].LodMeshes[0] = levels ? LATE : core::Name{};
				wall[row].LodMinimumDistances[0] = levels ? 1.0f : 0.0f;
			}
			wall[boned].Mesh = BENT;
			wall[boned].SkinCount = step == 8 || step == 9 ? 1 : 0;
			if (step == 0 || step == 4 || step >= 8) ++revision;
			if (step == 9) passedOn = wall;
			shots.push_back(shoot(wall, revision, eyeAt(step)));
		}
		return shots;
	};
	const auto flown = course(false);
	const auto fresh = course(true);
	for (size_t at = 0; at < flown.size(); at++) {
		INFO("step " << at);
		CHECK(flown[at].first == fresh[at].first);
		// The two that changed on the way are drawn by themselves until all are ordered anew.
		CHECK(flown[at].second >= fresh[at].second);
		CHECK(flown[at].second <= fresh[at].second + 2);
		if (at == 0) continue;
		// Pictures that never change would agree about nothing.
		CHECK(flown[at].first != flown[at - 1].first);
	}

	// Nothing is left of the levels and bones a list had before: a renderer that never drew
	// such a list draws the same.
	render::test::FixtureDevice clean;
	clean.Initialise();
	prepare(clean);
	CHECK(flown.back().first == shootOn(clean, wall, 1, eyeAt(11)).first);
	CHECK(flown[9].first == shootOn(clean, passedOn, 2, eyeAt(9)).first);
}

TEST_CASE(
	"values of a shader that change in each frame show, and nothing is ordered again",
	"[render][gpu][promised][.]"
) {
	const render::SceneTarget target{192, 192};
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	const core::Name PAINT("promised-rows.paint");
	const auto assembled = render::AssembleShader(
		"paint",
		"#pragma parameter vec3 tint = 0, 1, 0\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = tint; }\n",
		{}
	);
	REQUIRE(assembled.Error.empty());
	render::ShaderCompiler compiler;
	const auto forward = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, "paint");
	const auto gbuffer = compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, "paint");
	INFO(forward.Error << gbuffer.Error);
	REQUIRE(fixture.Render.AddMaterialShader(PAINT, forward.SpirV, {}, gbuffer.SpirV));

	const std::vector<scene::DrawInstance> other = Boxes(9'000, -45.0f);
	uint64_t revision = 0;
	const auto shoot = [&](const std::vector<scene::DrawInstance> &rows) {
		render::View view;
		view.Target = &target;
		view.World = 987;
		view.WorldName = core::Name("painted-rows");
		view.Instances = rows;
		view.InstanceRevision = ++revision;
		view.Camera.FarPlane = 500;
		view.OverrideLighting = true;
		view.Lighting.Ambient = {1, 1, 1};
		render::OverlayImage overlay;
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
		return render::test::CaptureResource(
				   fixture.Render,
				   core::Name("composed-image"),
				   view.Slot,
				   target.Width,
				   target.Height,
				   render::test::ImageFormat::Bgra8Unorm
		)
			.Bytes;
	};
	const auto course = [&](bool afresh) {
		std::vector<scene::DrawInstance> wall = Boxes(12'000, -30.0f);
		for (size_t at = 0; at < wall.size(); at++) {
			wall[at].Mesh = {};
			if (at % 10 == 0) wall[at].Shader = PAINT;
		}
		std::vector<std::vector<std::byte>> shots;
		(void)shoot(wall);
		for (int step = 0; step < 10; step++) {
			// Painted boxes before the eye take another colour, and one goes to where it was not.
			for (const size_t at : {9'150, 9'160, 9'450}) {
				const std::array tint{step % 2 == 0 ? 1.0f : 0.0f, 0.1f * static_cast<float>(step), 0.2f};
				std::ranges::copy(tint, std::begin(wall[at].MaterialParameters));
				wall[at].MaterialParameterMask = 1;
			}
			wall[9'152].Frame.Position.Z += 0.5f;
			if (afresh) (void)shoot(other);
			const auto work = engine::testing::CountWork([&] { shots.push_back(shoot(wall)); });
			// The mask is new in the first of them.
			if (step > 0) CHECK((work["render.scene.order"].Hits > 0) == afresh);
		}
		return shots;
	};
	const auto kept = course(false);
	const auto fresh = course(true);
	for (size_t at = 0; at < kept.size(); at++) {
		INFO("step " << at);
		CHECK((kept[at] == fresh[at]));
		if (at > 0) CHECK((kept[at] != kept[at - 1]));
	}
}

// A view whose caller promises its rows draws what one without a promise does.

#include "RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <capture/SceneRowWatch.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.render.promisedrowsgpu")
TEST_DEPENDS("engine.render.fixtures")

using namespace engine;

namespace {
	const core::Name LATE("promised-rows.late");

	// A wall of boxes before the eye and as many again behind it. Some are see-through, some
	// want a mesh that is not there yet.
	std::vector<scene::DrawInstance> Boxes(size_t count, float depth) {
		std::vector<scene::DrawInstance> rows(count);
		for (size_t at = 0; at < count; at++) {
			scene::DrawInstance &row = rows[at];
			row.Source = at + 1;
			row.Frame.Position = {
				static_cast<float>(at % 300) - 150.0f,
				static_cast<float>(at / 300 % 60) - 30.0f,
				at % 2 == 0 ? depth : -depth
			};
			row.HalfExtent = {0.35f, 0.4f, 0.3f};
			row.Tint = {static_cast<float>(at % 7) / 7.0f, static_cast<float>(at % 11) / 11.0f, 0.6f};
			row.Transparency = at % 13 == 0 ? 0.5f : 0.0f;
			if (at % 17 == 0) row.Mesh = LATE;
		}
		// The first box behind the eye has a second part before it, far down the list.
		rows.back().Source = 2;
		rows.back().Variant = 1;
		rows.back().Frame.Position = {0.0f, 0.0f, depth};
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
		std::vector<Shot> shots;
		const auto shoot = [&](const std::vector<scene::DrawInstance> &rows,
							   uint64_t revision,
							   float turn,
							   core::Vector3 eye = {}) {
			render::View view;
			view.Target = &target;
			view.World = 979;
			view.WorldName = core::Name("promised-rows");
			view.Instances = rows;
			view.InstanceRevision = promised ? revision : 0;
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

		// Boxes that go with the distance, measured from each eye anew.
		for (size_t at = 0; at < wall.size(); at += 6)
			if (at != 15'150) wall[at].LodHideDistance = 32.0f;
		wallRevision = ++last;
		twice(0.0f);
		shoot(wall, wallRevision, 0.0f, {0.0f, 0.0f, 12.0f});
		// They stand evenly about -3, so as many are left from either side, but not the same.
		shoot(wall, wallRevision, 0.0f, {-18.0f, 0.0f, 0.0f});
		shoot(wall, wallRevision, 0.0f, {12.0f, 0.0f, 0.0f});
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
		CHECK(different >= 14);
	}
}

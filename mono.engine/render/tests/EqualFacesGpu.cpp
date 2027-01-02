// Which of two faces in one plane is seen does not depend on the other parts of a place.
//
// Built places are full of parts whose faces lie in one plane. Their depths are equal, so the
// one that is drawn first is seen, and a lamp that blinks must not have a floor elsewhere
// change its colour.

#include "RenderFixture.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

TEST_SUITE_ID("engine.render.equalfacesgpu")
TEST_DEPENDS("engine.render.fixtures")

using namespace engine;

namespace {
	constexpr uint32_t WIDTH = 256, HEIGHT = 192;
	// The lamp hangs to the right of this column, and nothing else does.
	constexpr uint32_t LAMP_FROM = 200;

	struct Place {
		ecs::Store Store{"equal-faces"};
		ecs::Entity Workspace, Pane;
		// So many that the last rows of a list, which take the places of these, are of both walls.
		std::array<ecs::Entity, 6> Lamp;

		// `looks` is how many materials the walls have, in turns.
		explicit Place(size_t pairs, size_t looks) {
			Store.SetResource(render::DrawList{});
			Workspace = scene::InstallServices(Store);
			for (size_t pair = 0; pair < pairs; pair++) {
				if (pair == pairs / 3) {
					for (size_t at = 0; at < Lamp.size(); at++)
						Lamp[at] = Add(
							{6.6f, 1.6f - float(at) * 0.3f, -10.0f}, {0.6f, 0.2f, 0.6f}, {1.0f, 0.9f, 0.4f}
						);
					Pane = Add({-1.5f, -3.0f, -9.0f}, {9.0f, 3.0f, 0.1f}, {1.0f, 1.0f, 1.0f});
				}
				// One wall before the eye and one behind it, which the mirror shows.
				const bool behind = pair % 2 != 0;
				const size_t at = pair / 2, column = at % 10;
				// The mirror shows the lowest row alone, where the last ones are to be.
				const size_t row = behind ? 4 - at / 10 % 5 : at / 10 % 5;
				const core::Vector3 middle{
					float(column) * 0.95f - 6.0f,
					float(row) * 0.95f + (behind ? -4.0f : -1.0f),
					behind ? 5.0f : -10.0f
				};
				for (size_t one = 0; one < 2; one++) {
					const float red = one == 0 ? 0.9f : 0.1f;
					const ecs::Entity part = Add(
						// A third of them lies aside of the other one of the pair, in its plane.
						middle + core::Vector3{pair % 3 == 0 && one == 1 ? 0.4f : 0.0f, 0.0f, 0.0f},
						{0.9f, 0.9f, 0.5f},
						{red, float(at % 5) * 0.2f, 1.0f - red}
					);
					Write<scene::Visual>(part, [&](scene::Visual &visual) {
						if (pair % 5 == 1) visual.CastShadow = one == 0;
						if (pair % 7 == 2) visual.Transparency = 0.5f;
					});
					if (looks > 1) {
						scene::SurfaceAppearance surface;
						surface.SpecularFactor = float((pair * 2 + one) * 7 % looks) / float(looks);
						Store.Set(part, surface);
					}
				}
			}
		}

		ecs::Entity Add(core::Vector3 at, core::Vector3 size, core::Color3 tint) {
			scene::PartDesc desc;
			desc.Frame.Position = at;
			desc.Size = size;
			const ecs::Entity part = scene::MakePart(Store, desc);
			REQUIRE(Store.SetParent(part, Workspace));
			Write<scene::Visual>(part, [&](scene::Visual &visual) { visual.Tint = tint; });
			return part;
		}

		template <class Component, class Change> void Write(ecs::Entity part, Change change) {
			const Component *held = Store.Get<Component>(part);
			Component value = held == nullptr ? Component{} : *held;
			change(value);
			Store.Set(part, value);
		}

		// One change after the other, each there and back again. The parts take turns at going
		// first, so that the rows that fill the gaps are not the same ones every time.
		void Blink(int frame) {
			const bool on = frame % 2 == 0;
			const int what = frame / 2 % 5;
			for (size_t at = 0; at < Lamp.size(); at++) {
				const ecs::Entity part = Lamp[(at * 5 + size_t(frame) / 3) % Lamp.size()];
				if (what == 4) {
					Write<scene::LODHider>(part, [&](scene::LODHider &hider) {
						hider.Distance = on ? 1.0f : 1000.0f;
					});
					continue;
				}
				Write<scene::Visual>(part, [&](scene::Visual &visual) {
					if (what == 0) visual.Transparency = on ? 0.5f : 0.0f;
					if (what == 1) visual.Visible = !on;
					if (what == 2) visual.CastShadow = !on;
					if (what == 3) visual.Transparency = on ? 1.0f : 0.0f;
				});
			}
		}
	};
}

TEST_CASE("equal faces keep their colours while a lamp blinks", "[render][gpu][equal-faces][.]") {
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	struct Size {
		size_t Pairs, Looks;
	};
	const auto [pairs, looks] = GENERATE(Size{100, 1}, Size{100, 30}, Size{600, 40});
	const bool moves = GENERATE(false, true);
	const bool capture = GENERATE(false, true);
	CAPTURE(pairs, looks, moves, capture);
	constexpr int FRAMES = 200;

	const auto course = [&](bool blinks) {
		render::test::FixtureDevice fixture;
		fixture.Initialise();
		Place place(pairs, looks);
		const render::SceneTarget target{WIDTH, HEIGHT};
		scene::SurfacePane pane;
		pane.Centre = {-1.5f, -3.0f, -8.95f};
		pane.Normal = {0.0f, 0.0f, 1.0f};
		pane.First = {4.5f, 0.0f, 0.0f};
		pane.Second = {0.0f, 1.5f, 0.0f};
		std::vector<std::vector<std::byte>> shots;
		std::array<std::vector<scene::DrawInstance>, 2> buffers;
		for (int frame = 0; frame < FRAMES; frame++) {
			if (blinks) place.Blink(frame);
			scene::SyncRendered(place.Store);
			place.Store.SetFrame(1.0f / 60.0f, 1.0f);
			render::CollectInstances(place.Store);
			const render::DrawList &list = *place.Store.Resource<render::DrawList>();
			std::vector<scene::DrawInstance> &rows = buffers[frame % 2];
			rows = list.Instances;
			for (scene::DrawInstance &row : rows)
				if (capture && row.Source == place.Pane.Id) row.Surface = 0;

			render::View view;
			view.Target = &target;
			view.World = 1013;
			view.WorldName = core::Name("equal-faces");
			view.Instances = rows;
			view.InstanceRevision = list.RowsRevision;
			view.Written = &list.Written;
			view.Camera.FarPlane = 500;
			if (moves) view.CameraFrame.Position = {float(frame) * 0.004f, float(frame) * 0.002f, 0.0f};
			view.OverrideLighting = true;
			view.Lighting.Ambient = {1, 1, 1};
			// A sun would tell of the lamp by the reach of its shadow map.
			view.Lighting.Direct = {0, 0, 0};
			render::SurfaceView surface;
			if (capture) {
				const auto eye = scene::ReflectCamera(pane, view.CameraFrame, {});
				REQUIRE(eye.Renders);
				surface.Frame = eye.Frame;
				surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
				surface.PaneCentre = pane.Centre;
				surface.PaneNormal = pane.Normal;
				surface.PaneFirst = pane.First;
				surface.PaneSecond = pane.Second;
				surface.Width = surface.Height = 256;
				view.Surfaces = {&surface, 1};
			}
			render::OverlayImage overlay;
			REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
			shots.push_back(
				render::test::CaptureResource(
					fixture.Render,
					core::Name("composed-image"),
					view.Slot,
					WIDTH,
					HEIGHT,
					render::test::ImageFormat::Bgra8Unorm
				)
					.Bytes
			);
			place.Store.ClearChanges();
		}
		return shots;
	};
	const auto differing = [](const std::vector<std::byte> &left, const std::vector<std::byte> &right) {
		size_t pixels = 0;
		for (size_t at = 0; at < left.size(); at += 4)
			if (at / 4 % WIDTH < LAMP_FROM &&
				!std::equal(left.begin() + at, left.begin() + at + 4, right.begin() + at))
				pixels++;
		return pixels;
	};

	const auto still = course(false);
	const auto blinking = course(true);
	size_t frames = 0, pixels = 0, most = 0, jumps = 0, lamp = 0;
	for (size_t at = 0; at < still.size(); at++) {
		const size_t other = differing(still[at], blinking[at]);
		frames += other != 0 ? 1 : 0;
		pixels += other;
		most = std::max(most, other);
		if (!moves && at > 0) jumps += differing(blinking[at], blinking[at - 1]);
		lamp += still[at] != blinking[at] ? 1 : 0;
	}
	CAPTURE(frames, pixels, most, jumps);
	CHECK(pixels == 0);
	CHECK(jumps == 0);
	// The lamp itself is another in most frames, or it would prove nothing.
	CHECK(lamp > FRAMES / 5);
}

// What a world on its way in costs the thread that draws, to a scene for rays.
// Run with `just bench suite.engine.render.bench.rayarrival`.

#include "../tests/raytrace/WideLand.hpp"
#include "FrameDevice.hpp"
#include "RendererAccess.hpp"
#include "raytrace/RayScene.hpp"

#include <engine/testing/Bench.hpp>

#include <algorithm>
#include <chrono>
#include <iostream>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.bench.rayarrival")
TEST_DEPENDS("engine.render.raytrace")

namespace {
	using namespace engine;

	// Milliseconds a `Sync` took, and the worst and the middle one of many.
	struct Waits {
		std::vector<double> Each;
		void Take(auto &&work) {
			const auto start = std::chrono::steady_clock::now();
			work();
			Each.push_back(
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()
			);
			// The rest of a frame, which work on other threads goes on in.
			SDL_Delay(4);
		}
		void Say(const std::string &name) {
			std::ranges::sort(Each);
			std::cout << name << ": middle " << Each[Each.size() / 2] << " ms, one in fifty "
					  << Each[Each.size() * 49 / 50] << " ms, worst " << Each.back() << " ms of "
					  << Each.size() << " frames\n";
		}
	};
}

// The land comes in 1,024 things a frame, and with them the meshes they are first to
// wear. Then one thing a frame comes and goes, and one image that nothing wears.
BENCH("Ray scene · 131,072 things arrive", 1) {
	static bool said = false;
	if (said) return;
	said = true;
	render::bench::Device &device = render::bench::Gpu();
	const std::vector<scene::DrawInstance> land = render::test::WideLand(device.Render).Rows;
	render::RendererAccess::Impl &state = *render::RendererAccess::State(device.Render);
	std::vector<scene::DrawInstance> rows;
	rows.reserve(land.size() + 1);
	render::View view;
	view.World = 99;
	view.WorldName = core::Name("arrival");
	view.CameraFrame.Position = {0.0f, 60.0f, 0.0f};
	render::RayScene &scene = render::RaySceneFor(state, view, render::RayUse::Light);
	const auto sync = [&] {
		view.Instances = rows;
		scene.Thin({}, 0, {0.0f, 60.0f, 0.0f}, 590.0f);
		scene.Sync(state, view, {});
		(void)scene.Geometry.TakeChanges();
	};
	Waits arriving, arrived, changing, streaming;
	while (rows.size() < land.size()) {
		const size_t from = rows.size(), to = std::min(land.size(), from + 1024);
		rows.insert(rows.end(), land.begin() + ptrdiff_t(from), land.begin() + ptrdiff_t(to));
		++view.InstanceRevision;
		arriving.Take([&] { sync(); });
	}
	int frames = 0;
	for (; frames < 2000 && !scene.Complete(); ++frames)
		arrived.Take([&] { sync(); });
	for (int frame = 0; frame < 200; ++frame) {
		if (frame % 2 == 0) {
			rows.insert(rows.begin() + 5000, land.front());
			rows[5000].Source = land.size() + 1 + size_t(frame);
		} else {
			rows.erase(rows.begin() + 5000);
		}
		++view.InstanceRevision;
		changing.Take([&] { sync(); });
	}
	assets::TextureData image;
	image.Width = image.Height = 64;
	image.Pixels.assign(64 * 64 * 4, std::byte{128});
	for (int frame = 0; frame < 200; ++frame) {
		device.Render.AddTexture(core::Name("arrival." + std::to_string(frame)), image);
		streaming.Take([&] { sync(); });
	}
	std::cout << "with 4 ms of waiting in each frame, " << frames << " frames after the last row, "
			  << scene.Geometry.TriangleCount() << " triangles\n";
	arriving.Say("rows arrive");
	if (!arrived.Each.empty()) arrived.Say("the rest is built");
	changing.Say("one row comes or goes");
	streaming.Say("an image nothing wears arrives");
}

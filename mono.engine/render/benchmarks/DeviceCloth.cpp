// Sheets of cloth solved by the CPU against the same ones on a headless device.
// Run with `just device-cloth-bench`.
//
// Each scene is sheets hung by their top edge in wind, every other one over a
// ball, all at rest in their swing before they are timed. Printed for each: a
// tick of the CPU solver with its workers, drawing included; and with the device
// solving, the tick, and how much longer a frame takes than one with no step,
// from recording to the device falling idle.

#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/deform/ClothSystem.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/SceneTarget.hpp>
#include <engine/render/View.hpp>
#include <engine/render/compute/MeshDeform.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/DeviceCloth.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <chrono>
#include <cstdio>
#include <stdexcept>

TEST_SUITE_ID("engine.render.bench.device-cloth")

namespace {
	using namespace engine;
	using namespace engine::render;
	using ClothClock = std::chrono::steady_clock;
	using core::Vector3;

	constexpr float TICK = 1.0f / 60.0f;
	const core::Name WORLD("device-cloth-bench");

	double Milliseconds(ClothClock::time_point since) {
		return std::chrono::duration<double, std::milli>(ClothClock::now() - since).count();
	}

	void Fill(ecs::Store &store, int sheets, int side) {
		for (int s = 0; s < sheets; ++s) {
			const Vector3 at(float(s % 16) * 8.0f, 10.0f, float(s / 16) * 8.0f);
			const ecs::Entity group = store.CreateInstance(scene::ClothGroupClass());
			const ecs::Entity lattice = store.CreateInstance(scene::ClothLatticeClass());
			const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
			store.SetParent(lattice, group);
			store.SetParent(anchor, lattice);
			auto *row = store.GetMutable<scene::ClothLattice>(lattice);
			row->Columns = row->Rows = side;
			row->Origin = core::CFrame(at);
			store.GetMutable<scene::ClothGroup>(group)->Wind = Vector3(0, 0, 12);
			if (s % 2 != 0) continue;
			const ecs::Entity ball = store.CreateInstance(scene::PartClass());
			store.GetMutable<scene::Transform>(ball)->Frame = core::CFrame(at + Vector3(0, 0, 1.2f));
			scene::Collider collider = *store.Get<scene::Collider>(ball);
			collider.Shape = scene::ShapeKind::Sphere;
			collider.Extent = Vector3(1, 1, 1);
			store.Set(ball, collider);
			store.GetMutable<scene::Bounds>(ball)->HalfExtent = Vector3(1, 1, 1);
		}
	}

	void Compare(Renderer &renderer, SceneTarget &target, int sheets, int side) {
		constexpr int WARM = 60, TIMED = 60;
		double host = 0.0;
		{
			ecs::Store store("cloth-host");
			Fill(store, sheets, side);
			for (int i = 0; i < WARM; ++i)
				deform::StepCloth(store, TICK, true);
			const auto since = ClothClock::now();
			for (int i = 0; i < TIMED; ++i)
				deform::StepCloth(store, TICK, true);
			host = Milliseconds(since) / TIMED;
			deform::ForgetCloth(store);
		}
		ecs::Store store("cloth-device");
		Fill(store, sheets, side);
		View view;
		view.World = 12;
		view.WorldName = WORLD;
		view.Target = &target;
		SDL_GPUDevice *device = RendererAccess::State(renderer)->Device;
		double stepping = 0.0;
		const auto frames = [&](int count, bool step) {
			const auto since = ClothClock::now();
			stepping = 0.0;
			for (int i = 0; i < count; ++i) {
				const auto ticked = ClothClock::now();
				PublishMeshDeformReadbacks(renderer, store, WORLD);
				if (step) deform::StepCloth(store, TICK, true);
				scene::MeshDeformRows rows;
				scene::CollectMeshDeformers(store, rows);
				stepping += Milliseconds(ticked) / count;
				view.MeshDeformers = rows.Rows;
				view.DeformSeconds += TICK;
				OverlayImage overlay;
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
				view.MeshDeformers = {};
				SDL_WaitForGPUIdle(device);
			}
			return Milliseconds(since) / count;
		};
		frames(WARM, true);
		const double still = frames(TIMED, false);
		const double moving = frames(TIMED, true);
		const bool taken = LastMeshDeformFrame(renderer).ClothParticles == uint32_t(sheets * side * side);
		std::printf(
			"%4d sheets of %3d x %3d: cpu tick %8.3f ms | device: tick %6.3f, frame and solve %6.3f ms%s\n",
			sheets,
			side,
			side,
			host,
			stepping,
			moving - still - stepping,
			taken ? "" : " (solved here: too little to be worth it)"
		);
		std::fflush(stdout);
		deform::ForgetCloth(store);
	}
}

BENCH("device cloth against the cpu", 1) {
	scene::EnsureClassTree();
	parallel::Jobs::Start(0);
	{
		SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
		Renderer renderer;
		if (!SDL_Init(SDL_INIT_VIDEO) || !renderer.Initialise(nullptr))
			throw std::runtime_error("no device to solve with");
		SceneTarget target(64, 48);
		for (const auto [sheets, side] :
			 {std::pair(1, 16),
			  {1, 32},
			  {1, 64},
			  {1, 128},
			  {8, 16},
			  {32, 16},
			  {128, 16},
			  {32, 32},
			  {128, 32}})
			Compare(renderer, target, sheets, side);
		renderer.Shutdown();
	}
	parallel::Jobs::Stop();
}

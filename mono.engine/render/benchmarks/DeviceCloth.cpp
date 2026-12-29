// Sheets of cloth solved by the CPU against the same ones on a headless device.
// Run with `just bench suite.engine.render.bench.device-cloth`.
//
// Most scenes are sheets hung by their top edge in wind, every other one over a
// ball, all at rest in their swing before they are timed. The flag fields are 8
// x 8 poles, each flying a flag by its edge in gusting wind (the cloth plan's
// field budget: 0.6 ms of host and 2 ms of device a frame), with their contact
// against the poles by particle, by edge, or none. Printed for each: a tick of
// the CPU solver with its workers, drawing included; and with the device
// solving, the tick, how much longer a frame takes than one with no step, from
// recording to the device falling idle, and the device's own time for the
// solve by its timestamps.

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
#include <cmath>
#include <cstdio>
#include <functional>
#include <stdexcept>

TEST_SUITE_ID("engine.render.bench.device-cloth")

namespace {
	using namespace engine;
	using namespace engine::render;
	using ClothClock = std::chrono::steady_clock;
	using core::Vector3;

	constexpr float TICK = 1.0f / 60.0f;
	// The fall the earlier numbers were taken at, not what a new group has.
	constexpr Vector3 HEAVY{0.0f, -196.2f, 0.0f};
	const core::Name WORLD("device-cloth-bench");

	double Milliseconds(ClothClock::time_point since) {
		return std::chrono::duration<double, std::milli>(ClothClock::now() - since).count();
	}

	void Hung(ecs::Store &store, int sheets, int side) {
		for (int s = 0; s < sheets; ++s) {
			const Vector3 at(float(s % 16) * 8.0f, 10.0f, float(s / 16) * 8.0f);
			const ecs::Entity group = store.CreateInstance(scene::ClothGroupClass());
			store.GetMutable<scene::ClothGroup>(group)->Gravity = HEAVY;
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

	// Flags of `side` x `side` particles, 6 by 4 studs, each flown from a pole
	// 0.15 studs round by its edge, in rows of 8; with `touch`, meeting it.
	void Field(ecs::Store &store, int sheets, int side, scene::ClothCollisionMode contact, bool touch) {
		for (int s = 0; s < sheets; ++s) {
			const Vector3 foot(float(s % 8) * 12.0f, 0.0f, float(s / 8) * 12.0f);
			const ecs::Entity pole = store.CreateInstance(scene::PartClass());
			store.GetMutable<scene::Transform>(pole)->Frame = core::CFrame(foot + Vector3(0, 6, 0));
			scene::Collider collider = *store.Get<scene::Collider>(pole);
			collider.Shape = scene::ShapeKind::Cylinder;
			collider.Extent = Vector3(0.15f, 6.0f, 0.15f);
			store.Set(pole, collider);
			store.GetMutable<scene::Bounds>(pole)->HalfExtent = collider.Extent;

			const ecs::Entity group = store.CreateInstance(scene::ClothGroupClass());
			store.GetMutable<scene::ClothGroup>(group)->Gravity = HEAVY;
			const ecs::Entity lattice = store.CreateInstance(scene::ClothLatticeClass());
			const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
			store.SetParent(lattice, group);
			store.SetParent(anchor, lattice);
			auto *row = store.GetMutable<scene::ClothLattice>(lattice);
			row->Columns = row->Rows = side;
			row->Width = 6.0f;
			row->Height = 4.0f;
			row->Origin = core::CFrame(foot + Vector3(3.2f, 10.0f, 0));
			auto *held = store.GetMutable<scene::ClothAnchor>(anchor);
			held->Region = scene::ClothAnchorRegion::Edge;
			held->Edge = scene::ClothEdge::Left;
			held->Target = pole;
			auto *settings = store.GetMutable<scene::ClothGroup>(group);
			settings->CollisionMode = contact;
			settings->CollideWithParts = touch;
		}
	}

	// Every flag's wind blows along it in gusts of its own phase.
	void Gust(ecs::Store &store, int frame) {
		const float seconds = float(frame) * TICK;
		int flag = 0;
		store.Query<scene::ClothGroup>().Each([&](ecs::Entity, scene::ClothGroup &group) {
			const float phase = float(flag++) * 0.7f;
			group.Wind = Vector3(
				16.0f + 10.0f * std::sin(0.9f * seconds + phase),
				0.0f,
				4.0f * std::sin(1.7f * seconds + phase)
			);
		});
	}

	struct Layout {
		const char *Name;
		int Sheets, Side;
		std::function<void(ecs::Store &, int, int)> Fill;
		std::function<void(ecs::Store &, int)> Tick;
	};

	void Compare(Renderer &renderer, SceneTarget &target, const Layout &layout) {
		const int sheets = layout.Sheets, side = layout.Side;
		constexpr int WARM = 60, TIMED = 60;
		int frame = 0;
		const auto tick = [&](ecs::Store &store) {
			if (layout.Tick) layout.Tick(store, frame);
			++frame;
		};
		double host = 0.0;
		{
			ecs::Store store("cloth-host");
			layout.Fill(store, sheets, side);
			for (int i = 0; i < WARM; ++i) {
				tick(store);
				deform::StepCloth(store, TICK, true);
			}
			const auto since = ClothClock::now();
			for (int i = 0; i < TIMED; ++i) {
				tick(store);
				deform::StepCloth(store, TICK, true);
			}
			host = Milliseconds(since) / TIMED;
			deform::ForgetCloth(store);
		}
		frame = 0;
		ecs::Store store("cloth-device");
		layout.Fill(store, sheets, side);
		View view;
		view.World = 12;
		view.WorldName = WORLD;
		view.Target = &target;
		SDL_GPUDevice *device = RendererAccess::State(renderer)->Device;
		double stepping = 0.0, solving = 0.0;
		const auto frames = [&](int count, bool step) {
			const auto since = ClothClock::now();
			stepping = solving = 0.0;
			int timed = 0;
			for (int i = 0; i < count; ++i) {
				const auto ticked = ClothClock::now();
				PublishMeshDeformReadbacks(renderer, store, WORLD);
				if (step) {
					tick(store);
					deform::StepCloth(store, TICK, true);
				}
				scene::MeshDeformRows rows;
				scene::CollectMeshDeformers(store, rows);
				stepping += Milliseconds(ticked) / count;
				view.MeshDeformers = rows.Rows;
				view.DeformSeconds += TICK;
				OverlayImage overlay;
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
				view.MeshDeformers = {};
				SDL_WaitForGPUIdle(device);
				// Read the frame after its solve: the timestamps resolve when polled.
				if (const double ms = LastMeshDeformFrame(renderer).ClothDeviceMilliseconds;
					ms >= 0.0 && step) {
					solving += ms;
					++timed;
				}
			}
			solving = timed > 0 ? solving / timed : -1.0;
			return Milliseconds(since) / count;
		};
		frames(WARM, true);
		const double still = frames(TIMED, false);
		const double moving = frames(TIMED, true);
		const bool taken = LastMeshDeformFrame(renderer).ClothParticles == uint32_t(sheets * side * side);
		std::printf(
			"%-16s %4d sheets of %3d x %3d: cpu tick %8.3f ms | device: tick %6.3f, frame and solve %6.3f, "
			"solve on the device %6.3f ms%s\n",
			layout.Name,
			sheets,
			side,
			side,
			host,
			stepping,
			moving - still - stepping,
			solving,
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
			Compare(renderer, target, {"hung", sheets, side, Hung, {}});
		using Contact = scene::ClothCollisionMode;
		const auto field = [](Contact contact, bool touch) {
			return
				[=](ecs::Store &store, int sheets, int side) { Field(store, sheets, side, contact, touch); };
		};
		Compare(renderer, target, {"flags, no poles", 64, 32, field(Contact::Point, false), Gust});
		Compare(renderer, target, {"flags, point", 64, 32, field(Contact::Point, true), Gust});
		Compare(renderer, target, {"flags, edge", 64, 32, field(Contact::Edge, true), Gust});
		renderer.Shutdown();
	}
	parallel::Jobs::Stop();
}

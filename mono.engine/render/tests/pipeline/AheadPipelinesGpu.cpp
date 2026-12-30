// The slow pipelines that are made before anything asks for them: whoever asks gets one
// that works, once, and one that stops early leaves nothing behind.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "bodies/BodyField.hpp"
#include "water/WaterGpu.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <catch2/catch_test_macros.hpp>
#include <spdlog/logger.h>
#include <spdlog/sinks/callback_sink.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.render.aheadpipelinesgpu")
TEST_DEPENDS("engine.render.shaderbuildgpu")
TEST_DEPENDS("engine.render.water")

namespace {
	using namespace engine;
	using namespace engine::render;

	struct Pool {
		explicit Pool(unsigned workers = 4) {
			parallel::Jobs::Start(workers);
		}
		~Pool() {
			parallel::Jobs::Stop();
		}
	};

	// Warnings and errors logged while it lives.
	struct Complaints {
		std::mutex Lock;
		std::vector<std::string> Lines;
		spdlog::sink_ptr Sink;

		Complaints() {
			Sink = std::make_shared<spdlog::sinks::callback_sink_mt>(
				[this](const spdlog::details::log_msg &entry) {
					if (entry.level < spdlog::level::warn) return;
					const std::lock_guard guard(Lock);
					Lines.emplace_back(entry.payload.data(), entry.payload.size());
				}
			);
			core::Log::Logger().sinks().push_back(Sink);
		}
		~Complaints() {
			std::erase(core::Log::Logger().sinks(), Sink);
		}
	};

	RendererAccess::Impl &StateOf(test::FixtureDevice &device) {
		return *RendererAccess::State(device.Render);
	}

	// Water from side to side, seen from above it.
	test::CapturedImage Sea(test::FixtureDevice &device) {
		const core::Name world("ahead-world"), name("ahead");
		graph::RenderGraph graph;
		core::Name offender;
		REQUIRE(
			graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok
		);
		REQUIRE(device.Render.SetPipeline(name, graph));
		ecs::Store store("ahead");
		scene::RegisterSceneClasses();
		water::RegisterWaterTypes();
		const ecs::Entity workspace = scene::InstallServices(store);
		const ecs::Entity sea = store.CreateInstance(scene::WaterBodyClass(), "Sea");
		store.GetMutable<scene::WaterBody>(sea)->Shape = scene::WaterShape::Ocean;
		(void)store.SetParent(sea, workspace);
		SceneTarget target{160, 120};
		OverlayImage overlay;
		View view;
		view.World = 91;
		view.WorldName = world;
		view.Pipeline = name;
		view.Target = &target;
		view.CameraFrame = core::CFrame::LookAt({0, 20, 0}, {0, 0, -40});
		view.Damage = {.Scene = true, .Objects = true, .Environment = true};
		SyncWater(device.Render, store, world);
		for (int frame = 0; frame < 2; ++frame)
			REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
		REQUIRE(SDL_WaitForGPUIdle(StateOf(device).Device));
		device.Render.PumpCompute();
		return test::CaptureSlot(device.Render, view.Slot, target.Width, target.Height);
	}
}

TEST_CASE("pipelines made ahead are handed out once and draw alike", "[render][shader][gpu][water][.]") {
	Pool pool;
	Complaints complaints;
	test::FixtureDevice device, plain;
	device.Initialise();
	plain.Initialise();
	auto &state = StateOf(device);
	state.ReadyAhead();
	REQUIRE(state.Ahead != nullptr);
	// Not while a frame has just waited, and then all of it.
	state.HoldAhead();
	state.LookAhead();
	REQUIRE(state.WaterAhead == nullptr);
	state.AheadHeldAt -= 60.0;
	state.LookAhead();
	REQUIRE(state.WaterAhead != nullptr);

	// Whoever draws water gets the ones that were on their way, and the same picture.
	const auto ahead = Sea(device);
	CHECK(state.WaterAhead == nullptr);
	CHECK(state.Water->Surface != nullptr);
	CHECK(state.Water->Shallow != nullptr);
	CHECK(ahead.Bytes == Sea(plain).Bytes);

	// The kernels ask in their own words, which are the ones the list has.
	BodyDevice bodies;
	CHECK(LoadBodyKernels(state, bodies));
	std::set<SDL_GPUComputePipeline *> held(bodies.Kernels.begin(), bodies.Kernels.end());
	const auto load = [&](const ComputeShape &shape) {
		return state.LoadComputePipeline(
			shape.Name,
			shape.Samplers,
			shape.ReadBuffers,
			shape.WriteImages,
			shape.WriteBuffers,
			shape.ThreadsX,
			shape.ThreadsY,
			shape.Uniforms
		);
	};
	// The first who asks and the second both get one, and never the same.
	for (int ask = 0; ask < 2; ++ask)
		for (const std::span list : {AheadPipelines::Slowest(), AheadPipelines::OnAsking()})
			for (const ComputeShape &shape : list) {
				INFO(shape.Name);
				SDL_GPUComputePipeline *const made = load(shape);
				CHECK(made != nullptr);
				CHECK(held.insert(made).second);
			}
	CHECK(complaints.Lines.empty());
	ComputeShape other = AheadPipelines::Slowest().front();
	++other.Uniforms;
	CHECK(state.Ahead->Take(other) == nullptr);
	CHECK(complaints.Lines.size() == 1);
	for (SDL_GPUComputePipeline *const made : held)
		SDL_ReleaseGPUComputePipeline(state.Device, made);

	// One that goes while they are made. Its shutdown waits for what is on a thread.
	test::FixtureDevice brief;
	brief.Initialise();
	StateOf(brief).ReadyAhead();
	REQUIRE(StateOf(brief).Ahead != nullptr);
	StateOf(brief).StartAhead();
}

TEST_CASE("pipelines are made ahead a few at a time, and not while a frame waits", "[render][shader]") {
	Pool pool(16);
	const auto shapes = AheadPipelines::Slowest();
	std::mutex mutex;
	std::vector<std::string_view> begun;
	std::atomic<bool> open = false;
	const auto make = [&](const ComputeShape &shape) -> SDL_GPUComputePipeline * {
		{
			const std::scoped_lock lock(mutex);
			begun.push_back(shape.Name);
		}
		open.wait(false);
		return nullptr;
	};
	const auto count = [&] {
		const std::scoped_lock lock(mutex);
		return begun.size();
	};
	const auto reaches = [&](size_t wanted) {
		const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (count() < wanted && std::chrono::steady_clock::now() < end)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
		return count() == wanted;
	};
	const auto pass = [&](bool wide) {
		open = wide;
		open.notify_all();
	};
	// Half the pool does background tasks.
	const size_t width = std::min<size_t>(AheadPipelines::WIDTH, parallel::Jobs::WorkerCount() / 2);
	{
		AheadPipelines ahead(nullptr, shapes, make);
		CHECK(reaches(0));
		ahead.Resume();
		CHECK(reaches(width));
		// Those that are on a thread are finished, and no other is begun.
		ahead.Hold();
		pass(true);
		CHECK(reaches(width));
		ahead.Resume();
		CHECK(reaches(shapes.size()));
	}
	begun.clear();
	pass(false);
	{
		// Whoever asks before any was begun makes that one, and those after it go beside it.
		AheadPipelines ahead(nullptr, shapes, make);
		const size_t asked = shapes.size() - 2;
		CHECK(ahead.Take(shapes[asked]) == nullptr);
		CHECK(reaches(width));
		{
			const std::scoped_lock lock(mutex);
			CHECK(std::ranges::find(begun, shapes[asked + 1].Name) != begun.end());
		}
		pass(true);
		CHECK(reaches(shapes.size() - 1));
		CHECK(std::ranges::find(begun, shapes[asked].Name) == begun.end());
	}
	begun.clear();
	pass(false);
	{
		// A frame that can do without one asks whether it is there. That begins it alone, once and
		// though the rest is held, and says when it has come.
		AheadPipelines ahead(nullptr, shapes, make);
		const ComputeShape &rare = AheadPipelines::OnAsking().front();
		for (int frame = 0; frame < 3; ++frame) {
			CHECK_FALSE(ahead.Ready(rare));
			CHECK_FALSE(ahead.Ready(shapes[1]));
		}
		CHECK(reaches(2));
		CHECK(ahead.Arrivals() == 0);
		pass(true);
		const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (ahead.Arrivals() < 2 && std::chrono::steady_clock::now() < end)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		CHECK(ahead.Arrivals() == 2);
		CHECK(ahead.Ready(rare));
		CHECK(ahead.Ready(shapes[1]));
		ComputeShape other = rare;
		other.Name = "nobody-lists-this.comp";
		CHECK(ahead.Ready(other));
		// None of those is made with the rest.
		ahead.Resume();
		CHECK(reaches(shapes.size() + 1));
	}
}

TEST_CASE("nothing is made ahead without workers", "[render][shader][gpu][.]") {
	test::FixtureDevice device;
	device.Initialise();
	StateOf(device).ReadyAhead();
	StateOf(device).AheadHeldAt -= 60.0;
	StateOf(device).LookAhead();
	CHECK(StateOf(device).Ahead == nullptr);
	CHECK(StateOf(device).WaterAhead == nullptr);
}

#pragma once

// A world of smooth ground and a small picture of it, for the tests that look at one.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace engine::render::test {
	// Hills on hills, so there is a slope of every kind and no flat horizon.
	inline float Rough(uint64_t, double x, double z) {
		double sum = 0.0, height = 0.5, wave = 0.0004;
		for (int octave = 0; octave < 8; ++octave, height *= 0.5, wave *= 2.03)
			sum += height * std::sin(x * wave + 1.3 * octave) * std::cos(z * wave * 0.93 + 2.1 * octave);
		return float(sum);
	}

	// Threads that mesh the ground. Without them a frame does that itself, 2 ms of it at a time.
	struct GroundWorkers {
		GroundWorkers() {
			parallel::Jobs::Start(4);
		}
		~GroundWorkers() {
			parallel::Jobs::Stop();
		}
	};

	struct GroundWorld {
		// First, so that they outlast every task of the others.
		GroundWorkers Workers;
		FixtureDevice Device;
		ecs::Store Store{"terrain-picture"};
		std::optional<TerrainView> Ground;
		SceneTarget Target;
		OverlayImage Overlay;
		View Seen;

		GroundWorld(int width, int height) : Target{uint32_t(width), uint32_t(height)} {
			Device.Initialise();
			graph::RenderGraph graph;
			core::Name offender;
			const core::Name pipeline("terrain-picture");
			REQUIRE(
				graph::Build(graph::DefaultPbrDocument(), graph, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			REQUIRE(Device.Render.SetPipeline(pipeline, graph));
			scene::RegisterSceneClasses();
			scene::RegisterTerrainGenerator(core::Name("terrain_picture.Rough"), Rough);
			scene::InstallServices(Store);
			Settings().Smooth = true;
			Seen.World = 81;
			Seen.WorldName = core::Name("terrain-picture-world");
			Seen.Pipeline = pipeline;
			Seen.Target = &Target;
			Seen.OverrideLighting = true;
			Seen.Lighting.Direct = {1.6f, 1.5f, 1.3f};
			Seen.Lighting.Direction = core::Vector3{-0.5f, -0.6f, -0.4f}.Unit();
			Seen.Lighting.Ambient = {0.2f, 0.22f, 0.26f};
		}

		scene::SmoothTerrain &Settings() {
			return *Store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(Store));
		}
		scene::Terrain &Recipe() {
			return *Store.GetMutable<scene::Terrain>(scene::TerrainInstanceOf(Store));
		}
		ecs::Entity AddLayer(const char *name, scene::TerrainLayer layer) {
			const ecs::Entity made =
				Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainLayer")), name);
			REQUIRE(Store.SetParent(made, scene::TerrainInstanceOf(Store)));
			Store.Set(made, layer);
			return made;
		}
		const TerrainDevice &Drawn() {
			const auto &held = RendererAccess::State(Device.Render)->Terrain;
			REQUIRE(held != nullptr);
			return *held;
		}
		void Frame(bool wait = false) {
			CollectTerrain(Store, Ground);
			Seen.Terrain = Ground ? &*Ground : nullptr;
			REQUIRE(Device.Render.Render({&Seen, 1}, Overlay, nullptr, wait).Submitted);
		}
		// Frames until everything the eye needs is on the device. They only start tasks and fetch
		// what is done, so most of the time goes to the pause between them. The limit only ends a run
		// that hangs: a busy machine gives the tasks little time.
		size_t Settle() {
			size_t frames = 0;
			do {
				Frame();
				std::this_thread::sleep_for(std::chrono::milliseconds(8));
				REQUIRE(++frames < 40000);
			} while (!Drawn().Counts().Settled);
			return frames;
		}
		std::vector<uint8_t> Take(const char *name) {
			if (const char *folder = std::getenv("TERRAIN_PICTURES"))
				RequestSceneCapture(Device.Render, std::filesystem::path(folder) / name, 0);
			const uint64_t token = RequestSceneCapture(Device.Render, SceneCaptureRequest{.ViewSlot = 0});
			Frame(true);
			auto taken = TakeSceneCapture(Device.Render, token);
			REQUIRE(taken);
			return std::move(taken->Pixels);
		}
	};

	size_t Count(const std::vector<uint8_t> &pixels, auto &&counts) {
		size_t found = 0;
		for (size_t at = 0; at < pixels.size(); at += 4)
			found += counts(pixels[at], pixels[at + 1], pixels[at + 2]) ? 1 : 0;
		return found;
	}
}

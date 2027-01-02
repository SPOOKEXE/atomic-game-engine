#pragma once

// Starts `Lighting.luau` in one of its scenes, for the tests of the suite and of each scene.

#include <engine/core/Flags.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace engine::examples::testing {
	struct LightingSuite {
		std::filesystem::path Previous = core::Paths::Assets();
		ecs::Store World{"lighting_suite"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		std::string Error;

		LightingSuite() {
			core::Paths::SetAssetsOverride(core::Paths::Base().parent_path() / "assets");
		}
		LightingSuite(const LightingSuite &) = delete;
		LightingSuite &operator=(const LightingSuite &) = delete;
		~LightingSuite() {
			core::Flags::Reset();
			core::Paths::SetAssetsOverride(Previous);
		}

		// @param attributes What the run gives the demo, as `Scene=Courtyard,Panel=false`.
		bool Load(std::string_view attributes) {
			core::Flags::Reset();
			if (!DeclareFlags() ||
				core::Flags::Set("demo.attributes", attributes, core::FlagSource::CommandLine) !=
					core::FlagStatus::Applied)
				return false;
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfBoth();
			return LoadScene(World, Systems, ExamplePath("Lighting.luau"), Error, &Runtime, &limits);
		}

		// A tick of the world and the frame that shows it.
		void Tick(int count = 1) {
			for (int index = 0; index < count; ++index) {
				World.SetFrame(1.0f / 60.0f, 0.0f);
				Systems.Tick(World, 1.0f / 60.0f);
			}
		}

		// The folder that holds all of the scene on show.
		ecs::Entity Scene(std::string_view name) const {
			return World.FindFirstChild(scene::WorkspaceOf(World), name);
		}

		ecs::Entity Lighting() const {
			return scene::ServiceOf(World, ecs::Classes::Find(core::Name("Lighting")));
		}
	};
}

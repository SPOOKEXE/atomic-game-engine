#pragma once

// A stage with a world whose water it draws, and the picture rays settle on of it.

#include "../StageFixture.hpp"
#include "Truth.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/water/WaterStep.hpp>

#include <string>

namespace engine::render::test {
	// A shipped frame at the size of its view, by its profile's name.
	inline std::string FullSize(const char *name) {
		return Preset(name, "set \"scale\" \"1\" \"upscale\"\n");
	}

	struct WetStage : Stage {
		ecs::Store Store{"wet-stage"};
		ecs::Entity Workspace;

		WetStage(uint32_t width, uint32_t height) : Stage(width, height) {
			scene::RegisterSceneClasses();
			water::RegisterWaterTypes();
			Workspace = scene::InstallServices(Store);
			View.Lighting.Direct = {1.6f, 1.5f, 1.35f};
			View.Lighting.Direction = {0.35f, -0.8f, -0.45f};
			View.Lighting.Ambient = {0.3f, 0.36f, 0.45f};
			View.Camera.FieldOfViewRadians = 1.1f;
			View.Camera.FarPlane = 3000.0f;
		}

		// Still water without a net of light on its bed, which rays do not see.
		ecs::Entity Fill(scene::WaterShape shape, glm::vec3 at, glm::vec3 size) {
			const ecs::Entity body = Store.CreateInstance(scene::WaterBodyClass(), "Water");
			auto *water = Store.GetMutable<scene::WaterBody>(body);
			water->Shape = shape;
			water->Size = {size.x, size.y, size.z};
			water->ShoreFade = 0.0f;
			Store.GetMutable<scene::Transform>(body)->Frame.Position = {at.x, at.y, at.z};
			Store.GetMutable<scene::WaterWaves>(body)->Model = scene::WaterWaveModel::Calm;
			auto *look = Store.GetMutable<scene::WaterAppearance>(body);
			look->Foam = look->Ripples = look->Caustics = look->WetShore = 0.0f;
			REQUIRE(Store.SetParent(body, Workspace));
			return body;
		}

		HdrImage Settled(const std::string &name, int frames = 40) {
			++View.Slot;
			for (int frame = 0; frame < frames; ++frame) {
				SyncWater(Fixture.Render, Store, View.WorldName);
				Draw();
			}
			const HdrImage image = Capture("image-export");
			image.Save("water-" + name);
			return image;
		}

		// The settled picture with every ray followed, of the water as it is now.
		HdrImage Truth(const std::string &name) {
			SyncWater(Fixture.Render, Store, View.WorldName);
			HdrImage image = TracedTruth(*this, 256, 6);
			image.Save("water-" + name + "-reference");
			return image;
		}
	};
}

// What reflections cost the device in a glossy room that fills 1920x1080: the screen at each quality,
// with a baked `ReflectionProbe` and without, and the probe alone. The ways go by turns, so another
// program on the card weighs on all of them alike. Printed for a person to read:
// `just bench suite.engine.render.bench.reflections`.

#include "CostDevice.hpp"
#include "PassCosts.hpp"

#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/View.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/raytrace/ProbeBake.hpp>
#include <engine/render/raytrace/ReflectionPicture.hpp>
#include <engine/scene/environment/ReflectionProbe.hpp>
#include <engine/testing/Bench.hpp>

#include <algorithm>
#include <array>
#include <deque>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.bench.reflections")
TEST_DEPENDS("engine.render.reflectionprobegpu")

namespace {
	using namespace engine;
	using namespace engine::render;
	using scene::ScreenSpaceReflectionsQuality;

	assets::TextureData Even(uint8_t level) {
		assets::TextureData picture;
		picture.Width = picture.Height = 1;
		picture.Format = assets::TextureFormat::RGBA8;
		picture.Pixels.assign(4, std::byte{level});
		return picture;
	}

	// A room 12 by 4 by 12 metres of polished boxes with the eye in it and six posts of metal.
	struct Room {
		bench::CostDevice Device;
		SceneTarget Target{1920, 1080};
		View Eye;
		std::vector<scene::DrawInstance> Rows;

		Room() {
			Device.Initialise();
			graph::RenderGraph graph;
			core::Name offender;
			bench::Need(
				graph::Build(graph::DefaultPbrDocument(), graph, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			Eye.Pipeline = core::Name("reflection-cost");
			bench::Need(Device.Render.SetPipeline(Eye.Pipeline, graph));
			bench::Need(Device.Render.AddTexture(core::Name("cost.smooth"), Even(20)));
			bench::Need(Device.Render.AddTexture(core::Name("cost.black"), Even(0)));
			bench::Need(Device.Render.AddTexture(core::Name("cost.white"), Even(255)));
			const auto box =
				[this](core::Vector3 at, core::Vector3 half, core::Color3 colour) -> scene::DrawInstance & {
				scene::DrawInstance &row = Rows.emplace_back();
				row.Source = Rows.size();
				row.Frame.Position = at;
				row.HalfExtent = half;
				row.Tint = colour;
				row.RoughnessMap = core::Name("cost.smooth");
				row.MetalnessMap = core::Name("cost.black");
				return row;
			};
			box({0, -0.1f, 0}, {6, 0.1f, 6}, {0.5f, 0.35f, 0.2f});
			box({0, 4.1f, 0}, {6, 0.1f, 6}, {0.8f, 0.8f, 0.8f});
			box({-6.1f, 2, 0}, {0.1f, 2, 6}, {0.8f, 0.1f, 0.1f});
			box({6.1f, 2, 0}, {0.1f, 2, 6}, {0.1f, 0.7f, 0.1f});
			box({0, 2, -6.1f}, {6, 2, 0.1f}, {0.8f, 0.8f, 0.8f});
			box({0, 2, 6.1f}, {6, 2, 0.1f}, {0.2f, 0.3f, 0.9f});
			for (int post = 0; post < 6; ++post)
				box({float(post) * 1.6f - 4, 0.8f, -3}, {0.3f, 0.8f, 0.3f}, {0.9f, 0.7f, 0.2f}).MetalnessMap =
					core::Name("cost.white");
			Eye.World = 58;
			Eye.WorldName = core::Name("reflection-cost-world");
			Eye.Target = &Target;
			Eye.Instances = Rows;
			Eye.CameraFrame = core::CFrame({0, 1.7f, 5});
			Eye.OverrideLighting = true;
			Eye.Lighting.Direct = {0, 0, 0};
			Eye.Lighting.Ambient = Eye.Lighting.OutdoorAmbient = {0.3f, 0.3f, 0.3f};
			// Its light does not matter to what a read of it costs.
			const std::vector<float> light(256 * 256 * 4, 0.5f), met(256 * 256, 1.0f);
			bench::Need(
				Device.Render.AddTexture(core::Name("cost.room"), ReflectionPictureFrom(256, light, met))
			);
			// Four boxes in one another, the most a view reads.
			for (size_t index = 0; index < 4; ++index) {
				scene::ReflectionProbeState &probe = Eye.Lighting.ReflectionProbes[index];
				probe.Frame.Position = {0, 2, 0};
				probe.Size = {12, 4, 12};
				probe.Fade = index == 3 ? 0.0f : 3.0f;
				probe.Baked = core::Name("cost.room");
			}
		}

		void Draw() {
			OverlayImage overlay;
			Eye.Damage.Scene = true;
			(void)Device.Render.Render(std::span(&Eye, 1), overlay, nullptr, false);
		}
	};
}

BENCH("Reflections · 1920x1080, by turns", 1) {
	struct Way {
		const char *Name;
		ScreenSpaceReflectionsQuality Screen;
		size_t Probes;
	};
	constexpr std::array WAYS{
		Way{"off", ScreenSpaceReflectionsQuality::Off, 0},
		Way{"probe", ScreenSpaceReflectionsQuality::Off, 1},
		Way{"four-probes", ScreenSpaceReflectionsQuality::Off, 4},
		Way{"half", ScreenSpaceReflectionsQuality::Half, 0},
		Way{"half+probe", ScreenSpaceReflectionsQuality::Half, 1},
		Way{"full", ScreenSpaceReflectionsQuality::Full, 0},
		Way{"full+probe", ScreenSpaceReflectionsQuality::Full, 1},
	};
	Room room;
	std::deque<bench::PassCosts> costs;
	for (size_t way = 0; way < WAYS.size(); ++way)
		costs.emplace_back(room.Device.Render);
	for (int round = 0; round < 12; ++round)
		for (size_t way = 0; way < WAYS.size(); ++way) {
			room.Eye.Lighting.ScreenSpaceReflections = WAYS[way].Screen;
			// The one that does not fade is the last.
			std::array<scene::ReflectionProbeState, 4> boxes{};
			std::copy_n(room.Eye.Lighting.ReflectionProbes.begin(), 4, boxes.begin());
			if (WAYS[way].Probes == 1)
				std::swap(room.Eye.Lighting.ReflectionProbes[0], room.Eye.Lighting.ReflectionProbes[3]);
			room.Eye.Lighting.ReflectionProbeCount = WAYS[way].Probes;
			// Times come some frames late, so the first of a turn belong to the way before.
			for (int frame = 0; frame < 40; ++frame) {
				room.Draw();
				costs[way].Take(round > 0 && frame >= 12);
			}
			std::copy_n(boxes.begin(), 4, room.Eye.Lighting.ReflectionProbes.begin());
		}
	for (size_t way = 0; way < WAYS.size(); ++way)
		costs[way].Print(WAYS[way].Name);
}

// What an author waits for at the end of a bake.
BENCH("Reflections · blurred copies of 256 by 256 ways", 1) {
	static const std::vector<float> light(256 * 256 * 4, 0.5f), met(256 * 256, 1.0f);
	testing::Consume(ReflectionPictureFrom(256, light, met).Pixels.data());
}

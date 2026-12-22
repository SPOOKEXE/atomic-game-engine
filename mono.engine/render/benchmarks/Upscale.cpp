// Drawing a scene small and building it back up (R07): what finding the moved rows
// costs the CPU, and what each upscaling method costs the device. Run with
// `just upscale-bench`.

#include "upscale/TemporalViews.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/SceneTarget.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

TEST_SUITE_ID("engine.render.bench.upscale")
TEST_DEPENDS("engine.render.upscale")

namespace {
	using namespace engine;
	using namespace engine::render;
	using engine::testing::Consume;

	constexpr uint32_t ROWS = 100'000;

	// A view's rows, one in `every` of which moved since the frame before.
	void FindMoved(uint32_t every) {
		static std::vector<GpuInstance> rows(ROWS);
		static std::unordered_map<uint32_t, RowMotion> motions;
		RowMotion &motion = motions[every];
		if (every != 0)
			for (uint32_t row = 0; row < ROWS; row += every)
				rows[row].Position.x += 0.01f;
		motion.Begin(true);
		InstanceKey key{.World = core::Name("bench"), .Source = 0, .Variant = 0, .Fallback = 0};
		for (uint32_t row = 0; row < ROWS; ++row) {
			key.Source = row + 1;
			motion.Visit(row, key, rows[row], UINT32_MAX, 0, {});
		}
		motion.End({});
		Consume(motion.Words().data());
	}

	// The default frame, its scene drawn at `scale` and enlarged by `method`.
	std::string Upscaled(const std::string &method, const std::string &scale) {
		std::string text = graph::Write(graph::DefaultPbrDocument());
		const size_t post = text.find("node \"post\"");
		const std::string drawn = "reads \"wormholed\" \"colour\"";
		text.replace(text.find(drawn, post), drawn.size(), "reads \"upscaled\" \"colour\"");
		text.insert(
			post,
			"node \"temporal\" \"composite\" view\nset \"graph\" \"engine.upscale\"\n"
			"reads \"wormholed\" \"colour\"\nreads \"volume-lit\" \"opaque\"\nreads \"depth\"\n"
			"reads \"ordered-entities\"\nreads \"lod-instances\"\nwrites \"upscaled\" \"result\"\n"
		);
		return text + "set \"method\" \"" + method + "\" \"upscale\"\nset \"scale\" \"" + scale +
			   "\" \"upscale\"\n";
	}

	// 4,000 boxes on a floor at 1280 by 720, a quarter of them on the move.
	struct Device {
		Renderer Render;
		std::unique_ptr<SceneTarget> Target;
		std::vector<scene::DrawInstance> Rows;
		View Seen;
		std::optional<RenderPassTimes> Times;

		Device() {
			SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
			if (!SDL_Init(SDL_INIT_VIDEO) || !Render.Initialise(nullptr))
				throw std::runtime_error("no device to draw with");
			Target = std::make_unique<SceneTarget>(1280, 720);
			uint32_t state = 0x9E3779B9u;
			const auto spread = [&state] {
				state = state * 1664525u + 1013904223u;
				return float(state >> 8) * 0x1p-24f;
			};
			for (uint32_t index = 0; index < 4001; ++index) {
				scene::DrawInstance row;
				row.Source = index + 1;
				if (index == 0) {
					row.Frame = core::CFrame({0, -0.5f, 0});
					row.HalfExtent = {120, 0.5f, 120};
				} else {
					row.Frame = core::CFrame({spread() * 160 - 80, 0.6f, spread() * 160 - 80});
					row.HalfExtent = {0.3f, 0.3f + spread(), 0.3f};
					row.Tint = {0.3f + 0.6f * spread(), 0.3f + 0.6f * spread(), 0.3f + 0.6f * spread()};
				}
				Rows.push_back(row);
			}
			Seen.World = 1;
			Seen.Target = Target.get();
			Seen.Instances = Rows;
			Seen.OverrideLighting = true;
			Seen.CameraFrame = core::CFrame({0, 6, 60});
			Seen.Lighting.Direct = {1, 0.95f, 0.9f};
			Seen.Lighting.Direction = {0.4f, -0.8f, -0.4f};
			Seen.Lighting.OutdoorAmbient = {0.3f, 0.35f, 0.5f};
			Times.emplace(Render);
		}

		void Draw() {
			for (size_t row = 1; row < Rows.size(); row += 4)
				Rows[row].Frame.Position.X += 0.005f;
			Seen.Instances = Rows;
			Seen.Damage.Scene = true;
			OverlayImage overlay;
			Render.Render(std::span(&Seen, 1), overlay, nullptr, false);
		}

		// Frames of a document, after which it says what its passes cost.
		void Frames(const std::string &name, const std::string &text, uint32_t count) {
			const core::Name pipeline(name);
			static std::unordered_map<std::string, bool> made;
			if (!made[name]) {
				graph::PipelineDocument document;
				graph::RenderGraph graph;
				core::Name offender;
				if (graph::Read(text, document, offender) != graph::PipelineDocumentStatus::Ok ||
					graph::Build(document, graph, offender) != graph::PipelineDocumentStatus::Ok ||
					!Render.SetPipeline(pipeline, graph))
					throw std::runtime_error("no frame for " + name);
				Seen.Pipeline = pipeline;
				for (int frame = 0; frame < 8; ++frame)
					Draw();
				std::unordered_map<uint32_t, double> least;
				double whole = 1e9;
				for (int frame = 0; frame < 60; ++frame) {
					Draw();
					if (!Times->Update()) continue;
					double sum = 0.0;
					for (const auto &[pass, spent] : Times->Gpu()) {
						const auto [found, fresh] = least.try_emplace(pass, spent);
						if (!fresh) found->second = std::min(found->second, spent);
						sum += spent;
					}
					whole = std::min(whole, sum);
				}
				std::cout << name << ": the passes of a frame " << whole << " ms on the device";
				for (const char *pass : {"velocity", "upscale"})
					if (const auto found = least.find(core::Name(pass).Id()); found != least.end())
						std::cout << ", " << pass << " " << found->second;
				std::cout << "\n";
				made[name] = true;
			}
			Seen.Pipeline = pipeline;
			for (uint32_t frame = 0; frame < count; ++frame)
				Draw();
		}
	};
	Device &Gpu() {
		static Device device;
		return device;
	}
}

BENCH("RowMotion · 100,000 rows, none moved", 1) {
	FindMoved(0);
}

BENCH("RowMotion · 100,000 rows, one in a hundred moved", 1) {
	FindMoved(100);
}

BENCH("RowMotion · 100,000 rows, all moved", 1) {
	FindMoved(1);
}

BENCH("Frame · 1280x720 drawn at full size", 1) {
	Gpu().Frames("full size", graph::Write(graph::DefaultPbrDocument()), 1);
}

BENCH("Frame · 1280x720 from half, temporal", 1) {
	Gpu().Frames("temporal", Upscaled("temporal", "0.5"), 1);
}

BENCH("Frame · 1280x720 from half, fsr1", 1) {
	Gpu().Frames("fsr1", Upscaled("fsr1", "0.5"), 1);
}

BENCH("Frame · 1280x720 from half, fsr2", 1) {
	Gpu().Frames("fsr2", Upscaled("fsr2", "0.5"), 1);
}

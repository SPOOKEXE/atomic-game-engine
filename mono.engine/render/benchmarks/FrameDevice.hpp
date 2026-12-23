#pragma once

// One headless device and one busy scene for benchmarks of whole frames.

#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/SceneTarget.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/presentation/WorldView.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine::render::bench {
	// 4,000 boxes on a floor at 1280 by 720, a quarter of them on the move.
	struct Device {
		// Moves what moves in the scene by a frame.
		std::function<void(Device &)> Step = [](Device &device) {
			for (size_t row = 1; row < device.Rows.size(); row += 4)
				device.Rows[row].Frame.Position.X += 0.005f;
		};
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
			Step(*this);
			Seen.Instances = Rows;
			Seen.Damage.Scene = true;
			OverlayImage overlay;
			Render.Render(std::span(&Seen, 1), overlay, nullptr, false);
		}

		// Frames of a document, the first time saying what the named passes cost once
		// `warming` frames are past.
		void Frames(
			std::initializer_list<const char *> passes,
			const std::string &name,
			const std::string &text,
			uint32_t count,
			int warming = 8
		) {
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
				for (int frame = 0; frame < warming; ++frame)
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
				for (const char *pass : passes)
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
	inline Device &Gpu() {
		static Device device;
		return device;
	}
}

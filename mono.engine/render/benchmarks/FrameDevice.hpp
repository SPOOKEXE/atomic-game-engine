#pragma once

// One headless device and one busy scene for benchmarks of whole frames.

#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/SceneTarget.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/presentation/WorldView.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace engine::render::bench {
	// A card with nothing to do between two frames goes down to a tenth of its clock, and
	// the next frame is timed at that. This gives it copies to make in the meantime, for
	// `span` from now and never into a frame's own work.
	class Awake {
	  public:
		Awake(SDL_GPUDevice *device, std::chrono::duration<double> span) {
			if (span < std::chrono::milliseconds(10)) return;
			Worker = std::thread([device, until = std::chrono::steady_clock::now() + span] {
				SDL_GPUTextureCreateInfo info{};
				info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
				info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
				info.width = info.height = 2048;
				info.layer_count_or_depth = info.num_levels = 1;
				SDL_GPUTexture *const from = SDL_CreateGPUTexture(device, &info);
				SDL_GPUTexture *const to = SDL_CreateGPUTexture(device, &info);
				while (from != nullptr && to != nullptr && std::chrono::steady_clock::now() < until) {
					SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
					if (command == nullptr) break;
					SDL_GPUBlitInfo blit{};
					blit.source = {from, 0, 0, 0, 0, 2048, 2048};
					blit.destination = {to, 0, 0, 0, 0, 2048, 2048};
					for (int copy = 0; copy < 32; ++copy)
						SDL_BlitGPUTexture(command, &blit);
					SDL_GPUFence *const fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
					if (fence == nullptr) break;
					SDL_WaitForGPUFences(device, true, &fence, 1);
					SDL_ReleaseGPUFence(device, fence);
				}
				SDL_ReleaseGPUTexture(device, from);
				SDL_ReleaseGPUTexture(device, to);
			});
		}

		~Awake() {
			if (Worker.joinable()) Worker.join();
		}

	  private:
		// `std::jthread` joins by itself, and Apple's standard library does not have it.
		std::thread Worker;
	};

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
		// How long the last frame took the processor.
		std::chrono::duration<double> Spent{0.0};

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
			// Over well before the frame is handed in, which is the last thing it does.
			const Awake awake(RendererAccess::State(Render)->Device, Spent * 0.7);
			const auto start = std::chrono::steady_clock::now();
			Step(*this);
			Seen.Instances = Rows;
			Seen.Damage.Scene = true;
			OverlayImage overlay;
			Render.Render(std::span(&Seen, 1), overlay, nullptr, false);
			Spent = std::chrono::steady_clock::now() - start;
		}

		// Frames of a document, the first time saying what the named passes cost once
		// `warming` frames are past.
		void Frames(
			std::initializer_list<const char *> passes,
			const std::string &name,
			const std::string &text,
			uint32_t count,
			int warming = 8,
			int timed = 480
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
				std::unordered_map<uint32_t, std::vector<double>> taken;
				std::vector<double> whole;
				for (int frame = 0; frame < timed; ++frame) {
					Draw();
					if (!Times->Update()) continue;
					double sum = 0.0;
					for (const auto &[pass, spent] : Times->Gpu()) {
						taken[pass].push_back(spent);
						sum += spent;
					}
					whole.push_back(sum);
				}
				const auto say = [](const char *what, std::vector<double> &times) {
					std::ranges::sort(times);
					const auto at = [&](size_t percent) { return times[(times.size() - 1) * percent / 100]; };
					std::cout << "\n  " << what << " " << at(50) << " / " << at(95) << " / " << at(0);
				};
				std::cout << name << " at " << Target->Width << "x" << Target->Height << ", " << whole.size()
						  << " frames timed on the device, in ms as median / 95th percentile / least:";
				if (!whole.empty()) say("every pass", whole);
				for (const char *pass : passes)
					if (const auto found = taken.find(core::Name(pass).Id()); found != taken.end())
						say(pass, found->second);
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

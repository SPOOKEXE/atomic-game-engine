#pragma once

// The pipelines startup asks for, described first and built side by side after.
//
// Each is a driver compile, and with a cold driver cache the longest takes over a
// second. One batch waits for that one instead of for all of them in turn: on an RTX
// 4090 the 64 of them take 6.6 s one by one and 1.7 s on 24 threads. With a warm
// cache both take about 0.1 s.
// `ShaderBuild.hpp` says why SDL allows it.

#include "pipeline/TargetPipelines.hpp"

#include <SDL3/SDL_gpu.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::render {
	class StartupCompilation;

	class StartupPipelines {
	  public:
		// @param progress Told of each pipeline, and what cancels them. May be null.
		StartupPipelines(TargetPipelines &graphics, SDL_GPUDevice *device, StartupCompilation *progress)
			: Graphics(graphics), Device(device), Progress(progress) {}

		// Asks for a graphics pipeline. The arrays `info` points at may go after this
		// returns; its shaders have to live until `Build` has.
		//
		// One without a shader is left out, because whoever loaded the shader said why.
		//
		// @param slot     Where `Build` leaves it, or null when the device refuses.
		// @param name     A literal, for progress and for a refusal's log line.
		// @param optional Whether a refusal costs only a feature, and is a warning.
		void
		Add(TargetPipeline &slot,
			std::string_view name,
			const SDL_GPUGraphicsPipelineCreateInfo &info,
			bool optional = false);

		// Asks for a pipeline that `build` makes, stores and reports on itself, on
		// any thread and beside the others.
		void Add(std::string_view name, std::function<void()> build);

		// Builds everything asked for, in that order but side by side, and waits. Ask
		// for the slowest first, so that none of them is left running alone.
		//
		// Rethrows a cancellation or a failure once every thread is done and what was
		// built is in its slot, for the renderer's shutdown to release.
		//
		// @param serial Whether this thread builds them alone, as a Metal device needs.
		void Build(bool serial);

	  private:
		struct Row {
			std::string_view Name;
			// Set for a pipeline that builds itself, and nothing below is.
			std::function<void()> Self;
			TargetPipeline *Slot = nullptr;
			PipelineRecipe Recipe;
			bool Optional = false;
			SDL_GPUGraphicsPipeline *Built = nullptr;
			// SDL's error string is per thread.
			std::string Error;
		};

		void Make(Row &row) const;

		TargetPipelines &Graphics;
		SDL_GPUDevice *Device = nullptr;
		StartupCompilation *Progress = nullptr;
		std::vector<Row> Rows;
	};
}

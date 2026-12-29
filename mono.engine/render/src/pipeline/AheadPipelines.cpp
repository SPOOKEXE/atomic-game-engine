#include "pipeline/AheadPipelines.hpp"

#include <engine/core/Log.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <exception>
#include <utility>

namespace engine::render {
	std::span<const ComputeShape> AheadPipelines::Slowest() {
		// Those that take 60 ms or more with a cold cache.
		static constexpr std::array SHAPES{
			ComputeShape{"body-narrow-world.comp", 0, 8, 0, 3, 64},
			ComputeShape{"body-cast.comp", 0, 8, 0, 5, 64},
			ComputeShape{"body-narrow-hull.comp", 0, 8, 0, 3, 64},
			ComputeShape{"body-narrow-bounds.comp", 0, 7, 0, 3, 64},
			ComputeShape{"body-narrow-round.comp", 0, 8, 0, 3, 64},
			ComputeShape{"weather-shadow.comp", 0, 3, 1, 0, 8, 8},
			ComputeShape{"imagegraph.comp", 4, 0, 1, 0, 8, 8},
			ComputeShape{"imagegraph-r8.comp", 4, 0, 1, 0, 8, 8},
			ComputeShape{"imagegraph-wide.comp", 4, 0, 1, 0, 8, 8},
			ComputeShape{"imagegraph-rg16.comp", 4, 0, 1, 0, 8, 8},
			ComputeShape{"imagegraph-r16.comp", 4, 0, 1, 0, 8, 8},
			ComputeShape{"imagegraph-rg8.comp", 4, 0, 1, 0, 8, 8},
			// Seconds each, and only for worlds lit by rays, so last.
			ComputeShape{"ray-lighting-reflect.comp", 7, 8, 8, 1, 8, 8, 2},
			ComputeShape{"ray-lighting-bounce.comp", 7, 8, 8, 1, 8, 8, 2},
			ComputeShape{"ray-lighting-shadow.comp", 7, 8, 8, 0, 8, 8, 2},
		};
		return SHAPES;
	}

	AheadPipelines::AheadPipelines(SDL_GPUDevice *device, std::span<const ComputeShape> shapes, Maker make)
		: Device(device), Shapes(shapes), Made(shapes.size()), Work(shapes.size()), MakeOne(std::move(make)),
		  Scope(
			  std::in_place, "render.ahead", parallel::TaskLane::Background, core::ProfileCategory::Render
		  ) {}

	void AheadPipelines::Make(size_t index) {
		if (!Work.Take(index)) return;
		try {
			Made[index].store(MakeOne(Shapes[index]));
		} catch (const std::exception &failure) {
			// Finished all the same, or whoever takes it would wait without end.
			ENGINE_ERROR("{}: {}", Shapes[index].Name, failure.what());
		}
		Work.Finish(index);
	}

	void AheadPipelines::Begin(parallel::TaskScope &scope) {
		const std::scoped_lock lock(Mutex);
		for (; !Held && Running < WIDTH && Begun < Shapes.size(); ++Begun, ++Running)
			(void)scope.Start(
				"render.compute-ahead", [this, &scope, index = (First + Begun) % Shapes.size()] {
					Make(index);
					{
						const std::scoped_lock ended(Mutex);
						--Running;
					}
					Begin(scope);
				}
			);
	}

	void AheadPipelines::Resume() {
		{
			const std::scoped_lock lock(Mutex);
			Held = false;
		}
		Begin(*Scope);
	}

	void AheadPipelines::Hold() {
		const std::scoped_lock lock(Mutex);
		Held = true;
	}

	AheadPipelines::~AheadPipelines() {
		Scope.reset();
		for (std::atomic<SDL_GPUComputePipeline *> &made : Made)
			if (SDL_GPUComputePipeline *const left = made.exchange(nullptr); left != nullptr)
				SDL_ReleaseGPUComputePipeline(Device, left);
	}

	SDL_GPUComputePipeline *AheadPipelines::Take(const ComputeShape &shape) {
		const auto found = std::ranges::find(Shapes, shape.Name, &ComputeShape::Name);
		if (found == Shapes.end()) return nullptr;
		if (*found != shape) {
			ENGINE_WARN("{} is made ahead for other bindings than it is asked for", shape.Name);
			return nullptr;
		}
		const auto index = static_cast<size_t>(found - Shapes.begin());
		if (Work.Take(index)) {
			Work.Finish(index);
			{
				const std::scoped_lock lock(Mutex);
				if (Begun == 0) First = index;
			}
			Resume();
			return nullptr;
		}
		Work.Wait(index);
		return Made[index].exchange(nullptr);
	}
}

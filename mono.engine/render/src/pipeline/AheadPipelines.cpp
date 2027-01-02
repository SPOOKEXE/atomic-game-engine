#include "pipeline/AheadPipelines.hpp"

#include <engine/core/Log.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <exception>
#include <utility>

namespace engine::render {
	std::span<const ComputeShape> AheadPipelines::Slowest() {
		// Those that take 60 ms or more with a cold cache, but for the plants'.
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
			// Short ones, for the frame that shows a world's first plants.
			ComputeShape{"foliage-cull.comp", 0, 4, 0, 2, 64},
			ComputeShape{"foliage-args.comp", 0, 2, 0, 1, 64},
			ComputeShape{"crown-rows.comp", 1, 0, 0, 1, 64},
			// Seconds each, and only for worlds lit by rays, so last.
			ComputeShape{"ray-lighting-reflect.comp", 8, 8, 8, 1, 8, 8, 4},
			ComputeShape{"ray-lighting-bounce.comp", 8, 8, 8, 1, 8, 8, 4},
			ComputeShape{"ray-lighting-shadow.comp", 8, 8, 8, 0, 8, 8, 4},
		};
		return SHAPES;
	}

	std::span<const ComputeShape> AheadPipelines::OnAsking() {
		static constexpr std::array SHAPES{
			ComputeShape{"ray-lighting-occlusion.comp", 8, 8, 8, 0, 8, 8, 4},
			ComputeShape{"ray-lighting-glass.comp", 8, 8, 8, 1, 8, 8, 4},
			ComputeShape{"ray-lighting-path.comp", 8, 8, 8, 1, 8, 8, 4},
			ComputeShape{"ray-cache-fill.comp", 7, 8, 0, 1, 8, 8, 4},
		};
		return SHAPES;
	}

	const ComputeShape &AheadPipelines::ShapeAt(size_t index) const {
		return index < Shapes.size() ? Shapes[index] : OnAsking()[index - Shapes.size()];
	}

	std::optional<size_t> AheadPipelines::PlaceOf(const ComputeShape &shape) const {
		for (size_t index = 0; index < Made.size(); ++index) {
			if (ShapeAt(index).Name != shape.Name) continue;
			if (ShapeAt(index) == shape) return index;
			ENGINE_WARN("{} is made ahead for other bindings than it is asked for", shape.Name);
			return std::nullopt;
		}
		return std::nullopt;
	}

	AheadPipelines::AheadPipelines(SDL_GPUDevice *device, std::span<const ComputeShape> shapes, Maker make)
		: Device(device), Shapes(shapes), Made(shapes.size() + OnAsking().size()), Work(Made.size()),
		  MakeOne(std::move(make)), Wanted(Made.size()),
		  Scope(
			  std::in_place, "render.ahead", parallel::TaskLane::Background, core::ProfileCategory::Render
		  ) {}

	void AheadPipelines::Make(size_t index) {
		if (!Work.Take(index)) return;
		try {
			Made[index].store(MakeOne(ShapeAt(index)));
		} catch (const std::exception &failure) {
			// Finished all the same, or whoever takes it would wait without end.
			ENGINE_ERROR("{}: {}", ShapeAt(index).Name, failure.what());
		}
		Work.Finish(index);
		const std::scoped_lock lock(Mutex);
		if (Wanted[index]) Arrived.fetch_add(1, std::memory_order_release);
	}

	bool AheadPipelines::Ready(const ComputeShape &shape) {
		const std::optional<size_t> index = PlaceOf(shape);
		if (!index || Work.Done(*index, *index + 1)) return true;
		const std::scoped_lock lock(Mutex);
		if (!Wanted[*index]) {
			Wanted[*index] = true;
			(void)Scope->Start("render.compute-asked", [this, at = *index] { Make(at); });
		}
		return false;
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
		const std::optional<size_t> index = PlaceOf(shape);
		if (!index) return nullptr;
		if (Work.Take(*index)) {
			Work.Finish(*index);
			if (*index >= Shapes.size()) return nullptr;
			{
				const std::scoped_lock lock(Mutex);
				if (Begun == 0) First = *index;
			}
			Resume();
			return nullptr;
		}
		Work.Wait(*index);
		return Made[*index].exchange(nullptr);
	}
}

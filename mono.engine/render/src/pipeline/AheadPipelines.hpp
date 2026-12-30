#pragma once

// The compute pipelines that a driver takes long to compile and that no start needs, made
// on background tasks before anything asks for them.
//
// A world with loose rubble or an image graph asks for them in the frame that shows it
// first, one after another, and with a cold driver cache that frame lasted seconds. Made
// ahead, one that is there costs the frame nothing, and one that is on a thread is waited
// for while the rest go on.
//
// @tier L12 · client

#include "pipeline/SharedWork.hpp"

#include <engine/parallel/Tasks.hpp>

#include <SDL3/SDL_gpu.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace engine::render {
	// What `Renderer::Impl::LoadComputePipeline` is asked for.
	struct ComputeShape {
		// Has to outlive whoever holds it.
		std::string_view Name;
		uint32_t Samplers = 0, ReadBuffers = 0, WriteImages = 0, WriteBuffers = 0;
		uint32_t ThreadsX = 1, ThreadsY = 1;
		uint32_t Uniforms = 1;

		bool operator==(const ComputeShape &) const = default;
	};

	class AheadPipelines {
	  public:
		// Makes one pipeline, or null, on any thread.
		using Maker = std::function<SDL_GPUComputePipeline *(const ComputeShape &)>;

		// The engine's own, each beside those that are asked for with it. Each states the shape its owner
		// asks for.
		static std::span<const ComputeShape> Slowest();
		// Slow ones of worlds that few programs show. They are made once `Ready` is asked for them.
		static std::span<const ComputeShape> OnAsking();

		// Nothing is begun before `Resume` or `Take`.
		AheadPipelines(SDL_GPUDevice *device, std::span<const ComputeShape> shapes, Maker make);
		// Waits for what is on a thread, and releases what nobody took. Before the device goes.
		~AheadPipelines();
		AheadPipelines(const AheadPipelines &) = delete;
		AheadPipelines &operator=(const AheadPipelines &) = delete;

		// Gives a pipeline away, once. One that is being made is waited for. A frame that asks
		// for one will ask for its neighbours, so those are begun beside it, held or not.
		//
		// @return Null when the caller has to make it: it is not one of these, was taken
		//         before, was refused, or no task has begun it.
		// @threadsafe
		SDL_GPUComputePipeline *Take(const ComputeShape &shape);

		// Whether `Take` answers without a wait. If not, the pipeline is on its way from now on, held or
		// not, for a frame that can do without it until then.
		//
		// @return `true` as well for one that is not made ahead.
		// @threadsafe
		bool Ready(const ComputeShape &shape);

		// How many that `Ready` was asked for have come since. A picture drawn without one is out of
		// date when this changes.
		// @threadsafe
		uint64_t Arrivals() const {
			return Arrived.load(std::memory_order_acquire);
		}

		// For other pipelines that are made ahead. It ends before the device does.
		parallel::TaskScope &Tasks() {
			return *Scope;
		}

		// Begins them, `WIDTH` at a time, and goes on after a `Hold`.
		void Resume();
		// Begins no further one. For when a frame waited for shaders of its own, as those
		// need the cores and more of them may follow.
		void Hold();

		// How many are made at a time. Each keeps a core busy for up to seconds.
		static constexpr size_t WIDTH = 6;

	  private:
		// Begins as many as may be made now.
		// @threadsafe
		void Begin(parallel::TaskScope &scope);
		void Make(size_t index);
		// `Slowest`, and after them `OnAsking`.
		const ComputeShape &ShapeAt(size_t index) const;
		// The place of a shape, or null when it is not made here, which is said if only its name is.
		std::optional<size_t> PlaceOf(const ComputeShape &shape) const;

		SDL_GPUDevice *Device;
		std::span<const ComputeShape> Shapes;
		std::vector<std::atomic<SDL_GPUComputePipeline *>> Made;
		SharedWork Work;
		Maker MakeOne;
		std::atomic<uint64_t> Arrived = 0;
		// Guards the five after it. They are begun from `First` on, and round to it.
		std::mutex Mutex;
		std::vector<bool> Wanted;
		size_t First = 0, Begun = 0, Running = 0;
		bool Held = true;
		std::optional<parallel::TaskScope> Scope;
	};
}

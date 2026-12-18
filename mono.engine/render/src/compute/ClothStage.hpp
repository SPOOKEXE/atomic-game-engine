#pragma once

// Solves the cloth `deform` hands to the device (`scene::DeviceClothSheet`).
//
// Every sheet of every world lies in one set of buffers, and a colour of links is
// one dispatch over all of them, so the passes of a frame depend on the most
// substeps any sheet takes and not on how many sheets there are. The particles
// come back when the device is done with them, without anything waiting.
//
// Private to the renderer; `MeshDeformStage` owns it and draws what it solves.
//
// @tier L12 · client

#include "RendererAccess.hpp"

#include <engine/core/Name.hpp>
#include <engine/scene/deform/DeviceCloth.hpp>

#include <cstdint>
#include <memory>
#include <span>

struct SDL_GPUBuffer;

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	struct ClothSheetView {
		core::Name World;
		const scene::DeviceClothSheet *Sheet = nullptr;
	};

	class ClothStage {
	  public:
		explicit ClothStage(RendererAccess::Impl &host);
		~ClothStage();
		ClothStage(const ClothStage &) = delete;
		ClothStage &operator=(const ClothStage &) = delete;

		// Takes the steps each sheet has that the device has not taken, in a
		// command buffer of its own. A sheet named twice is stepped once. With
		// `timed`, the device's time for it is measured.
		void Run(std::span<const ClothSheetView> sheets, bool timed = false);

		// Takes in what has come back, without waiting.
		void Poll();

		// Offers `world`'s cloth a device and hands back where its particles were.
		void Publish(const ecs::Store &store, core::Name world);

		// Every sheet's particles, four floats each, and the first of one sheet;
		// null and ~0 when the device does not hold it.
		SDL_GPUBuffer *Positions() const;
		uint32_t FirstOf(core::Name world, const scene::DeviceClothSheet &sheet) const;

		// Particles held, and dispatches the last `Run` recorded.
		uint32_t Particles() const;
		uint32_t Dispatches() const;
		// The device milliseconds of the latest timed `Run` whose timestamps
		// resolved, negative before any.
		double DeviceMilliseconds() const;

		void Shutdown();

	  private:
		struct State;
		std::unique_ptr<State> Held;
	};
}

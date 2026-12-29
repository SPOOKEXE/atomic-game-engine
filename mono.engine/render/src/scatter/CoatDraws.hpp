#pragma once

// Which coated parts share a draw, and in what order.
//
// A coat costs a draw for each kind of piece and for each layer, so parts that can share one should,
// wherever they stand in the draw order. `DrawSlots` hands its coated parts in here as it walks, and
// draws them at the end: after every plain part, which then hides what lies behind it for nothing,
// and the nearest first. Their rows go to the device as an index stream of their own.
//
// @tier L12 · client

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	// How one part wears its coat.
	struct CoatSeen {
		// At most what the shader asks for, and 0 for a coat the skin alone shows. Not whole:
		// `DrawSlots` spreads the layers by it, so none of them pops as the eye comes closer.
		float Layers = 0.0f;
		// How tall the coat stands in the picture.
		float Pixels = 0.0f;
		// How far off the part is, in metres.
		float Distance = 0.0f;
		// A `ScatterPoints::Set`: its pieces, or null while the slices look for them and where there
		// are none.
		const void *Pieces = nullptr;
		// Whether it is past `CoatLook::Far`, so that no pixel of its skin looks for any.
		bool Blurred = false;

		// A draw has as many layers as its nearest part needs, so parts share one only on one step.
		uint32_t LayerStep() const;
		// Whether one draw can have both, given that they look the same.
		bool Joins(const CoatSeen &other) const;
		// Makes this what a draw of both needs.
		void Take(const CoatSeen &other);
	};

	class CoatDraws {
	  public:
		struct Draw {
			// What `Add` was told, and what the part that needs the most asks for.
			uint32_t Look = 0;
			CoatSeen Seen;
			// Its share of `Slots`.
			uint32_t First = 0, Count = 0;
		};

		CoatDraws() = default;
		CoatDraws(const CoatDraws &) = delete;
		CoatDraws &operator=(const CoatDraws &) = delete;
		~CoatDraws() {
			Release();
		}
		// To be called before the device goes.
		void Release();

		void Clear();
		bool Empty() const {
			return Parts.empty();
		}

		// @param look Parts with one number look the same. Small numbers, counted from 0.
		void Add(uint32_t look, uint32_t slot, const CoatSeen &seen);

		// Puts the draws, and the parts of each whose coat has depth, nearest first.
		std::span<const Draw> Sort();
		// The slots of the draws, one draw after the other. After `Sort`.
		std::span<const uint32_t> Slots() const {
			return Order;
		}

		// Sends the rows of `Slots` in commands of its own, which run before those being recorded, so
		// it may be called inside a pass.
		//
		// @param rows The resident row of each slot.
		// @return The index stream that `Draw::First` counts in, or null when it cannot be had.
		SDL_GPUBuffer *Send(SDL_GPUDevice *device, std::span<const uint32_t> rows);

	  private:
		struct Part {
			uint32_t Draw = 0, Slot = 0;
			float Distance = 0.0f;
		};
		struct Key {
			const void *Pieces = nullptr;
			uint32_t Look = 0;
			// `LayerStep`, and whether it is blurred.
			uint32_t Kind = 0;
			bool operator==(const Key &) const = default;
		};
		struct KeyHash {
			size_t operator()(const Key &key) const;
		};

		bool Reserve(SDL_GPUDevice *device, uint32_t rows);

		std::vector<Part> Parts;
		std::vector<Draw> Draws, Sorted;
		std::vector<uint32_t> Order, Places;
		std::unordered_map<Key, uint32_t, KeyHash> Known;
		Key LastKey;

		SDL_GPUDevice *Device = nullptr;
		SDL_GPUBuffer *Buffer = nullptr;
		SDL_GPUTransferBuffer *Transfer = nullptr;
		uint32_t Capacity = 0;
	};
}

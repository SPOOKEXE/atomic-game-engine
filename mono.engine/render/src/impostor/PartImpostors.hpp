#pragma once

// Which parts of a view are small enough to be drawn as impostors, and their
// drawing. `ImpostorLibrary` holds the atlases and `ImpostorNodes.cpp` draws.
//
// A part keeps its row on the device, its shadow and its place in every other
// pass: only the camera's own draw list lets go of it. While the two change over
// it is in both, and the impostor is dithered in over the mesh.
//
// @tier L12 · client

#include "RendererAccess.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "pipeline/TargetPipelines.hpp"

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	struct View;

	// How the camera sees sizes.
	struct PartImpostorEye {
		core::Vector3 Position;
		// Pixels one metre covers at a distance of one, or at any for a flat eye.
		float Focal = 1.0f;
		bool Flat = false;
	};

	// What the last selected view did, for panels and tests.
	struct PartImpostorCounts {
		// Parts drawn as impostors, and those of them still over their mesh.
		uint32_t Shown = 0;
		uint32_t Changing = 0;
		// Draw calls of their own.
		uint32_t Looks = 0;
		// Triangles of the coarsest meshes that were not drawn.
		uint64_t Spared = 0;
	};

	// The matrices of `impostor-velocity.frag`.
	struct ImpostorMotionViews {
		glm::mat4 Drawn{1.0f}, Current{1.0f}, Previous{1.0f};
	};

	class PartImpostors {
	  public:
		// Takes the rows an impostor replaces out of a camera's order, and asks the
		// library for the atlases that are missing.
		//
		// @param order  Indices of `rows`, whose first `opaque` are opaque.
		void Select(
			RendererAccess::Impl &state,
			const View &view,
			const PartImpostorEye &eye,
			std::span<const scene::DrawInstance> rows,
			std::vector<uint32_t> &order,
			size_t &opaque
		);

		// Forgets the last view's.
		void Clear();

		bool Draws() const {
			return !Shown.empty();
		}

		// Sends the list of what is shown, once the rows are packed and outside any
		// pass.
		bool Send(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);

		// Draws them into the open surface pass.
		//
		// @return How many draw calls that took.
		uint32_t Draw(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const glm::mat4 &viewProjection,
			TargetFormats formats
		);

		// The resident slots of those that left the draw list, for the `velocity`
		// node to look at.
		std::span<const uint32_t> Alone() const {
			return AloneSlots;
		}

		// Draws how far they moved since the last frame, over their own depth.
		//
		// @param before The motion rows and last frame's deformed vertices.
		uint32_t DrawMotion(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const ImpostorMotionViews &views,
			std::span<SDL_GPUBuffer *const, 2> before,
			TargetFormats formats
		);

		// The pipelines a part is baked with, for `DrawSlots` to find the packed one.
		//@{
		const TargetPipeline &Bake() const {
			return BakeWhole;
		}
		const TargetPipeline &PackedBake() const {
			return BakePacked;
		}
		//@}

		const PartImpostorCounts &Counts() const {
			return Last;
		}

		void Release(SDL_GPUDevice *device);

	  private:
		// Parts that share an atlas.
		struct Look {
			uint64_t Key = 0;
			const ImpostorAtlas *Atlas = nullptr;
			const MeshEntry *Mesh = nullptr;
			// The coarsest mesh's, and how wide it may be on the screen.
			uint32_t Triangles = 0;
			float Pixels = 0.0f;
			// Any row of it, and how many could be impostors.
			uint32_t Row = 0;
			uint32_t Wanting = 0;
			uint32_t First = 0;
			uint32_t Count = 0;
			float Specular = 1.0f;
			bool Fits = false;
			// Whether an author gave the distance.
			bool Asked = false;
		};
		struct ShownRow {
			// A row of the view, then its resident slot once that is known.
			uint32_t Row = 0;
			// How far the hand-over has come, in 63rds.
			uint32_t Fade = 0;
		};

		bool Load(RendererAccess::Impl &state);
		uint32_t
		LookOf(RendererAccess::Impl &state, const View &view, const scene::DrawInstance &row, uint32_t index);
		void Want(
			RendererAccess::Impl &state,
			const View &view,
			const Look &look,
			std::span<const scene::DrawInstance> rows
		);
		void BindShown(RendererAccess::Impl &state, SDL_GPURenderPass *pass);

		std::vector<Look> Looks;
		std::unordered_map<uint64_t, uint32_t> LookRows;
		std::vector<ShownRow> Shown;
		std::vector<uint32_t> ShownLooks, AloneSlots;
		PartImpostorCounts Last;

		SDL_GPUBuffer *Buffer = nullptr;
		SDL_GPUTransferBuffer *Transfer = nullptr;
		uint32_t Capacity = 0;
		bool Sent = false;

		bool Tried = false, MotionTried = false;
		TargetPipeline BakeWhole, BakePacked, Surface, Motion;
	};

	void ReleasePartImpostors(RendererAccess::Impl &state);
}

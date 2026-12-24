#pragma once

// Which parts of a view are small enough to be drawn as impostors, and their
// drawing. `ImpostorLibrary` holds the atlases and `ImpostorNodes.cpp` draws.
//
// A part keeps its row on the device and its place in every other pass: only the
// camera's own draw list lets go of it, and the sun's far map where the part is small
// in that too. While the two change over
// it is in both, and the impostor is dithered in over the mesh.
//
// @tier L12 · client

#include "RendererAccess.hpp"
#include "SceneDepth.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "pipeline/TargetPipelines.hpp"

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>

#include <algorithm>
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
		PassClip Drawn;
		glm::mat4 Current{1.0f}, Previous{1.0f};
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
		// @param viewProjection What they were drawn with, which `views.Drawn` was made of.
		// @param before The motion rows and last frame's deformed vertices.
		uint32_t DrawMotion(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const glm::mat4 &viewProjection,
			const ImpostorMotionViews &views,
			std::span<SDL_GPUBuffer *const, 2> before,
			TargetFormats formats
		);

		// A part in one of the sun's wide maps, by its resident slot and its look.
		struct ShadowRow {
			uint32_t Resident = 0, Look = 0, Map = 0;
		};
		static constexpr uint32_t NO_LOOK = UINT32_MAX;

		// Whether any part of the view has an atlas, so `ShadowLook` can find one.
		bool HasAtlas() const;

		// The look whose impostor stands for a part in a map of the sun, or `NO_LOOK`. A
		// thing is as wide in every picture of such a map, so nothing changes over. Only
		// what the camera has an atlas for has a look. Any thread may ask.
		//
		// @param focal Texels of the map one metre covers.
		uint32_t ShadowLook(
			const RendererAccess::Impl &state, const View &view, const scene::DrawInstance &row, float focal
		) const;

		// Sends the parts of every map. Outside any pass.
		bool SendShadows(
			RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, std::span<const ShadowRow> rows
		);

		bool CastsShadows(uint32_t map) const {
			return std::ranges::any_of(Cast, [map](const CastRun &run) { return run.Map == map; });
		}

		// Draws those of one map into the open depth pass.
		uint32_t DrawShadows(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			uint32_t map,
			const glm::mat4 &viewProjection,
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
		// Rows on the device, as `part-impostor.vert` reads them.
		struct RowBuffer {
			SDL_GPUBuffer *Buffer = nullptr;
			SDL_GPUTransferBuffer *Transfer = nullptr;
			uint32_t Capacity = 0;

			bool Send(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, std::span<const ShownRow> rows);
			void Release(SDL_GPUDevice *device);
		};
		static void BindRows(RendererAccess::Impl &state, SDL_GPURenderPass *pass, const RowBuffer &rows);

		std::vector<Look> Looks;
		std::unordered_map<uint64_t, uint32_t> LookRows;
		std::vector<ShownRow> Shown;
		std::vector<uint32_t> ShownLooks, AloneSlots;
		PartImpostorCounts Last;

		RowBuffer Rows;
		bool Sent = false;

		// The rows of a map that share a look lie together in `ShadowRows`.
		struct CastRun {
			uint32_t Look = 0, First = 0, Count = 0, Map = 0;
		};
		std::vector<CastRun> Cast;
		RowBuffer ShadowRows;

		bool Tried = false, MotionTried = false, ShadowTried = false;
		TargetPipeline BakeWhole, BakePacked, Surface, Motion, Shadow;
	};

	void ReleasePartImpostors(RendererAccess::Impl &state);
}

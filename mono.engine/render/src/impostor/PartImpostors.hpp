#pragma once

// Which parts of a view are small enough to be drawn as impostors, and their
// drawing. `ImpostorLibrary` holds the atlases and `ImpostorNodes.cpp` draws.
//
// A part keeps its row on the device and its place in every other pass: only the
// camera's own draw list lets go of it, a mirror or a doorway where the part is small in
// that picture, and the sun's far map where it is small in that. While the two change over
// it is in both, and the impostor is dithered in over the mesh.
//
// @tier L12 · client

#include "RendererAccess.hpp"
#include "SceneDepth.hpp"
#include "capture/PictureLighting.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "pipeline/TargetPipelines.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/core/types/Vector3.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/RowFacts.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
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
		// What the distances are multiplied by. `Focal` has it in it.
		float Detail = 1.0f;
	};

	// How a picture inside the view, such as a mirror's, looks at the parts.
	struct PartPictureLook {
		// One that is not used shows no impostors, and keeps its place in the list.
		bool Used = false;
		glm::mat4 ViewProjection{1.0f};
		PartImpostorEye Eye;
		// Which slots the picture may draw, by slot, or empty for all of them. Only read
		// by `SelectPictures`.
		std::span<const uint8_t> Drawn;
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
		// Parts drawn as impostors in the pictures inside the view, over all of them.
		uint32_t Pictured = 0;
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
			size_t &opaque,
			const scene::RowFacts *facts = nullptr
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

		// Finds and sends the parts that some pictures show as impostors, once the rows are
		// packed, outside any pass. They replace the ones asked for before.
		//
		// @param slots   How many of the first slots the pictures draw, all of them opaque.
		// @param promise A number that promises the same rows while it and their span stay
		//                the same, or zero for none. See `View::InstanceRevision`.
		void SelectPictures(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const View &view,
			uint32_t slots,
			std::span<const PartPictureLook> looks,
			uint64_t promise = 0
		);

		// Takes the slots an impostor stands for in one of them out of what its meshes are
		// drawn from. An empty mask means every slot, and stays empty when none is taken.
		void Hide(size_t picture, uint32_t slots, std::vector<uint8_t> &mask) const;

		bool DrawsPicture(size_t picture) const {
			return ShownInPicture(picture) != 0;
		}

		uint32_t ShownInPicture(size_t picture) const {
			uint32_t shown = 0;
			for (const LookRun &run : Pictured)
				shown += run.Map == picture ? run.Count : 0;
			return shown;
		}

		// Draws and lights those of one picture into its open pass.
		uint32_t DrawPicture(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			size_t picture,
			const glm::mat4 &viewProjection,
			const PictureLighting &light,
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
			const MotionViews &views,
			std::span<SDL_GPUBuffer *const, 2> before,
			TargetFormats formats
		);

		// How far a hand-over has come once only the impostor is left, in 63rds.
		static constexpr uint32_t WHOLE = 63;
		// A part in one of the sun's wide maps or one of the pictures, by its resident slot
		// and its look.
		struct ShadowRow {
			uint32_t Resident = 0, Look = 0, Map = 0, Fade = WHOLE;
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

		const ImpostorAtlas &ShadowAtlas(uint32_t look) const {
			return *Looks[look].Atlas;
		}

		// Sends the parts of every map. Outside any pass.
		bool SendShadows(
			RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, std::span<const ShadowRow> rows
		);

		bool CastsShadows(uint32_t map) const {
			return std::ranges::any_of(Cast, [map](const LookRun &run) { return run.Map == map; });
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
		// A shader of the engine's own, with how many of each it reads.
		struct Program {
			std::string_view Name;
			uint32_t Samplers = 0, Uniforms = 0, Storages = 0;
		};
		// One of the pipelines, while a task makes it.
		struct Build {
			// For the log.
			const char *Name;
			TargetPipeline *Slot;
			PipelineRecipe Recipe;
			Program Vertex, Fragment;
			SDL_GPUGraphicsPipeline *Made = nullptr;
			std::string Error{};
		};
		// Parts that share an atlas.
		struct Look {
			uint64_t Key = 0;
			const ImpostorAtlas *Atlas = nullptr;
			const MeshEntry *Mesh = nullptr;
			// The coarsest mesh's, and how wide it may be on the screen.
			uint32_t Triangles = 0;
			float Pixels = 0.0f;
			// The thickest row of it that could be one, which it is baked from, and how many
			// could be impostors.
			uint32_t Row = 0;
			float Thickness = 0.0f;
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

		// What decides about a row before its look does, held together because a view with
		// many pictures asks for each of them.
		struct Candidate {
			core::Vector3 Position;
			float Radius = 0.0f;
			// The distance an author gave, or nought.
			float Asked = 0.0f;
			uint32_t Row = 0;
		};
		static Candidate CandidateOf(const scene::DrawInstance &row, uint32_t index);
		// Whether an eye sees one small enough for some impostor.
		static bool SmallEnough(const Candidate &part, const PartImpostorEye &eye);
		// How far the hand-over of a small enough part has come, in 63rds, and nought while
		// its mesh stands alone. Counts it with those that want an atlas.
		uint32_t FadeOf(
			RendererAccess::Impl &state,
			const View &view,
			const PartImpostorEye &eye,
			const scene::DrawInstance &row,
			const Candidate &part,
			uint32_t &look
		);
		// Asks for the atlases that are missing and worth it.
		void
		WantAll(RendererAccess::Impl &state, const View &view, std::span<const scene::DrawInstance> rows);

		// Lists all pipelines in `Builds`.
		void Describe(RendererAccess::Impl &state);
		// Has them made behind the frame, because a driver that has not seen them takes long
		// for them. Parts stay meshes until they are there.
		//
		// @return Whether parts can be baked and drawn.
		bool Load(RendererAccess::Impl &state);
		// Puts what was made in its place.
		void Keep(RendererAccess::Impl &state);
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

		// The rows of a map or a picture that share a look lie together in their buffer.
		struct LookRun {
			uint32_t Look = 0, First = 0, Count = 0, Map = 0;
		};
		// Puts them together, and lists the runs.
		std::vector<ShownRow> Group(std::span<const ShadowRow> rows, std::vector<LookRun> &runs) const;
		std::vector<LookRun> Cast;
		RowBuffer ShadowRows;

		// The slots that only an impostor stands for in a picture.
		struct HiddenSlot {
			uint32_t Picture = 0, Slot = 0;
		};
		std::vector<LookRun> Pictured;
		std::vector<HiddenSlot> Hidden;
		RowBuffer PictureRows;
		// Every row that may end in an impostor, listed for the first picture and kept as long
		// as its rows are promised to be the same.
		struct CandidateList {
			std::vector<Candidate> Rows;
			const scene::DrawInstance *Of = nullptr;
			size_t Count = 0;
			uint64_t Promise = 0;
			bool Everywhere = false;
			// Whether it is of the view at hand.
			bool Listed = false;
		} Candidates;

		bool Tried = false;
		TargetPipeline BakeWhole, BakePacked, Surface, Motion, Shadow, Picture;
		std::vector<Build> Builds;
		// Goes before `Builds`, which its tasks write into.
		parallel::TaskScope Making{
			"render.part-impostors", parallel::TaskLane::Background, core::ProfileCategory::Render
		};
	};

	void ReleasePartImpostors(RendererAccess::Impl &state);
}

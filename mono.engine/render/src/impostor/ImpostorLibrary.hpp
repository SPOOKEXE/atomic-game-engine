#pragma once

// Octahedral impostors: a mesh seen from every side, drawn on the device into one
// atlas, and read back as a flat square that lights and shades like the mesh.
//
// `impostor-common.glsl` says how an atlas is laid out. One is made on this
// machine the first time something small on the screen asks for it, a few views a
// frame, and nothing is written to disk. `ImpostorLedger` decides which and when.
// Before it is used its picture is compared with the mesh's from directions it was
// not baked from. A mesh it does not do justice, such as a bare tree or a lattice, is
// refused and keeps its coarsest mesh, unless that one is further from the finest than
// the impostor is. A refused plant whose shade is still right casts that shade from its
// atlas where the sun's maps are coarse.
//
// Plants (`FoliageDevice`) and parts (`PartImpostors`) ask for their atlases
// here, and the `impostors` node does the baking.
//
// @tier L12 · client

#include "RendererAccess.hpp"
#include "impostor/ImpostorLedger.hpp"
#include "impostor/ImpostorPace.hpp"

#include <engine/core/Name.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/resources/TextureTable.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace engine::render {
	// Pixels along a view's side, and views along an atlas's, as in
	// `impostor-common.glsl`.
	inline constexpr uint32_t IMPOSTOR_TILE = 64;
	inline constexpr uint32_t IMPOSTOR_VIEWS = 16;
	// Mips of an atlas. The last has tiles of four pixels, which is one block of a packed one.
	inline constexpr uint32_t IMPOSTOR_LEVELS = 5;
	// How many times finer than the atlas a view is drawn before it is averaged.
	inline constexpr uint32_t IMPOSTOR_SAMPLES = 4;
	// Triangles a frame may draw to make one, which any device fast enough for this
	// engine does in under 2 ms. One view of a larger mesh is drawn whole.
	inline constexpr uint64_t IMPOSTOR_FRAME_TRIANGLES = 1'000'000;
	// Draw calls a frame may record to make one, so a mesh of many materials does not hold
	// the frame up either.
	inline constexpr uint64_t IMPOSTOR_FRAME_DRAWS = 64;
	// The same where `ImpostorPace` lets a frame draw more than one row.
	inline constexpr uint64_t IMPOSTOR_PACED_DRAWS = 256;

	// Views of a mesh a frame draws, of the `left` that are still wanted.
	//
	// @param draws What one view takes.
	uint32_t ImpostorViewsAFrame(uint64_t triangles, uint32_t left, uint64_t draws = 1);

	// Whether a texture is on the device in less detail than a view of an atlas is drawn in.
	bool BlursImpostor(const TextureTable &textures, core::Name name, core::Name owner);

	// Compares two pictures stored as an atlas stores colour, four bytes a pixel.
	// Each holds square views side by side.
	ImpostorMatch CompareImpostor(
		std::span<const uint8_t> mesh, std::span<const uint8_t> impostor, uint32_t width, uint32_t height
	);

	// How much of what covers less than half a pixel has to be drawn so that an impostor covers as
	// much as its mesh, for each of the four finest levels, packed as `ImpostorGap` of
	// `impostor-look.glsl` reads it. Nought for what is solid.
	//
	// @param mesh, impostor Pictures as for `CompareImpostor`, with the area they cover in alpha.
	float ImpostorThin(
		std::span<const uint8_t> mesh, std::span<const uint8_t> impostor, uint32_t width, uint32_t height
	);

	// Makes of such a picture what is drawn of it: a pixel is there or it is not.
	void CutImpostor(std::span<uint8_t> impostor, uint32_t width, float thin);

	// Where a camera or a sun map looks from: the point, with one in w, or the way
	// to a flat eye with nought.
	glm::vec4 ImpostorEye(const glm::mat4 &viewProjection);

	// The view at a place on the atlas, in tiles.
	ImpostorAxes ImpostorAxesAt(glm::vec2 place);

	// From the mesh to the clip space of a view's own tile.
	glm::mat4 ImpostorClip(const ImpostorBox &box, const ImpostorAxes &axes);

	// Puts what is drawn next in one column of the bake's row.
	void ImpostorColumn(SDL_GPURenderPass *pass, uint32_t column);

	// The images a bake draws into.
	inline constexpr std::array<SDL_GPUTextureFormat, 3> IMPOSTOR_FORMATS{
		SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
		SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
		SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
	};

	// `Look` of `impostor-square.glsl`.
	struct ImpostorLookUniforms {
		glm::vec4 Eye{0.0f};
		glm::vec4 Centre{0.0f};
		glm::vec4 Half{1.0f};
	};

	// Bytes of one atlas: a byte a pixel in each image where the device reads BC7, and
	// four where it does not.
	uint64_t ImpostorAtlasBytes(bool packed);

	class ImpostorLibrary {
	  public:
		// Starts a view, dropping what the last one wanted.
		void Begin(SDL_GPUDevice *device, uint64_t frame);

		// The finished atlas of a key, or null. One made from another recipe is
		// still shown while its mesh is the same.
		const ImpostorAtlas *Find(uint64_t key, const MeshEntry &mesh);

		// The atlas of a key that may cast shade and not be shown, or null.
		const ImpostorAtlas *FindShade(uint64_t key, const MeshEntry &mesh);

		// Says that a coarse sun map of this frame draws a key. Only then is an atlas
		// kept for shade alone, and one that goes without for a while is released.
		// Comes before `Want`.
		void KeepShade(uint64_t key) {
			Ledger.KeepShade(key);
		}

		// Asks for an atlas, unless there is one of this recipe or it was refused.
		// `Draw` is only called before the next `Begin`, and `Mesh` is only read before it.
		void Want(ImpostorSubject subject) {
			Ledger.Want(std::move(subject));
		}

		// Says that this view will want atlases once what they are drawn with is there.
		void Await() {
			Ledger.Await();
		}

		// Whether `Step` has something to do.
		bool Pending() const {
			// `Step` also gives the working images back once they have rested.
			return Ledger.Pending() || RowDepth != nullptr;
		}

		// Does the frame's share of the work: some views of a row, or some rows, or the check
		// of a whole atlas. Outside any pass.
		void Step(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);

		// Says whether a command buffer `Step` recorded into reached the device.
		void Submitted(const void *command, bool reached);

		// Binds an atlas's three images at the first three fragment slots.
		void Bind(SDL_GPURenderPass *pass, const ImpostorAtlas &atlas) const;

		// Changes every frame while something is being baked, and zero otherwise,
		// so a still picture is drawn again until its impostors are done. What has no
		// place left does not count.
		uint64_t WorkSignature() const {
			return Ledger.WorkSignature();
		}

		// For panels and tests.
		//@{
		size_t Ready() const {
			return Ledger.Ready();
		}
		size_t Refused() const {
			return Ledger.Refused();
		}
		size_t Held() const {
			return Ledger.Held();
		}
		// Leaves less room than `IMPOSTOR_BUDGET` does, for a test that fills it.
		void Limit(size_t places) {
			Most = places;
			Ledger.Offer(std::min(Ledger.Offered(), Most));
		}
		// Whether finished atlases are kept in blocks.
		bool Packs() const {
			return PackPipeline != nullptr;
		}
		// Bytes of the atlases, and of what a bake needs beside them.
		uint64_t Bytes() const;
		uint64_t WorkBytes() const;
		// Triangles the last `Step` that drew anything drew.
		uint64_t WorkTriangles() const {
			return Drawn;
		}
		// How many atlases were drawn so far, those that were drawn again with them.
		uint64_t Bakes() const {
			return Baked;
		}
		// The last check of a key, if it has had one.
		const ImpostorMatch *MatchOf(uint64_t key) const {
			return Ledger.MatchOf(key);
		}
		//@}

		void Release(SDL_GPUDevice *device);

	  private:
		bool Load(RendererAccess::Impl &state);
		// Whether an atlas can be made, and it is known how it is kept: `Arriving` is done, or there
		// is none.
		bool PipelinesThere();
		// Tells the ledger how many atlases the budget holds.
		void Offer();
		// Notes how long the last frame lasted, for `Pace`.
		void Time();
		// Whether the frame may draw another row for this mesh after what it drew.
		bool MayGoOn(const ImpostorSubject &subject, uint32_t rows) const;
		bool LoadWork(RendererAccess::Impl &state);
		void ReleaseWork(SDL_GPUDevice *device);
		// Takes the images of the places that were given up, and keeps one set for the next
		// bake, which costs less than letting them go and asking for them again.
		void Collect(SDL_GPUDevice *device);
		// Draws the next views of a row, and averages it down to tiles after the last.
		bool DrawRow(
			SDL_GPUCommandBuffer *command,
			const ImpostorSubject &subject,
			const ImpostorSubject::Drawer &draw,
			const ImpostorBox &box,
			std::span<const ImpostorAxes> axes
		);
		bool Bake(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const ImpostorSubject &subject,
			ImpostorLedger::Entry &entry
		);
		// Copies a packed row to its part of `BlocksDown`.
		bool Fetch(SDL_GPUCommandBuffer *command, uint32_t row);
		// Packs a drawn row into `Blocks`, after the row before it is fetched from there.
		bool Pack(SDL_GPUCommandBuffer *command);
		// Brings the packed atlas from `BlocksDown` into its images, without waiting for the
		// device.
		void Carry(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, ImpostorLedger::Entry &entry);
		// All views are in the atlas.
		void Finish(ImpostorLedger::Entry &entry);
		bool Check(SDL_GPUCommandBuffer *command, const ImpostorSubject &subject, const ImpostorAtlas &atlas);
		// Has a drawn check read back.
		//
		// @return Whether that is on its way.
		bool Recall(RendererAccess::Impl &state);
		// Has what was read back compared, and takes the answer. Neither waits for the device nor
		// for the comparison.
		void Settle(RendererAccess::Impl &state);
		void Abandon();
		// To the start of a bake.
		void Rewind();
		static void DropAtlas(SDL_GPUDevice *device, ImpostorAtlas &atlas);

		ImpostorLedger Ledger;
		size_t Most = MAXIMUM_IMPOSTORS;
		// The images of an atlas nobody has.
		ImpostorAtlas Spare;
		uint64_t Frame = 0;
		// The frame `Step` last worked in: once a frame, however many views.
		uint64_t Worked = 0;

		// The row of the bake in hand, and its views that are drawn.
		uint32_t Row = 0;
		uint32_t Column = 0;
		// Whether the check in hand has the picture of a coarser mesh too, and whether all of
		// it is drawn.
		bool Beside = false, Checked = false;
		// `Beside` of the check that is read back.
		bool ReadBeside = false;
		// What this frame drew.
		uint64_t Drawn = 0;
		uint64_t Baked = 0;
		uint64_t MadeAt = 0;
		ImpostorPace Pace;
		// When the last frame that baked was, and which.
		uint64_t TimedAt = 0, TimedFrame = 0;
		// The command buffer the last step was recorded into, until it is known to
		// have been submitted.
		const void *Recorded = nullptr;

		// How the impostor matched, and how the coarser mesh did. A comparison takes several
		// milliseconds in an unoptimised build.
		using Verdict = std::array<ImpostorMatch, 2>;
		std::optional<parallel::Arrival<Verdict>> Comparing;
		// `CheckPipeline` and `PackPipeline` while they are made. Nothing is baked until then.
		struct Pipelines {
			SDL_GPUGraphicsPipeline *Check = nullptr;
			SDL_GPUComputePipeline *Pack = nullptr;
		};
		std::optional<parallel::Arrival<Pipelines>> Arriving;
		parallel::TaskScope Comparisons{
			"render.impostors", parallel::TaskLane::Background, core::ProfileCategory::Render
		};

		SDL_GPUGraphicsPipeline *CheckPipeline = nullptr;
		// Null where the device cannot read what it makes.
		SDL_GPUComputePipeline *PackPipeline = nullptr;
		SDL_GPUSampler *Clamp = nullptr;
		bool Tried = false;

		// One row of views drawn large, kept while there is something to bake.
		std::array<SDL_GPUTexture *, 3> RowImages{};
		SDL_GPUTexture *RowDepth = nullptr;
		// The check's three pictures, and where they are read back.
		SDL_GPUTexture *MeshPicture = nullptr, *ImpostorPicture = nullptr, *CoarsePicture = nullptr;
		SDL_GPUTransferBuffer *Readback = nullptr;
		// The blocks of one row, and those of a whole atlas on their way into its images.
		SDL_GPUBuffer *Blocks = nullptr;
		SDL_GPUTransferBuffer *BlocksDown = nullptr, *BlocksUp = nullptr;
		// Of the blocks, and of the check's pictures.
		SDL_GPUFence *Fence = nullptr, *CheckFence = nullptr;
	};

	void ReleaseImpostors(RendererAccess::Impl &state);
	uint64_t ImpostorWorkSignature(const RendererAccess::Impl &state);
}

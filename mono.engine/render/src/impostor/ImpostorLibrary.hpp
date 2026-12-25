#pragma once

// Octahedral impostors: a mesh seen from every side, drawn on the device into one
// atlas, and read back as a flat square that lights and shades like the mesh.
//
// `impostor-common.glsl` says how an atlas is laid out. One is made on this
// machine the first time something small on the screen asks for it, a few views a
// frame, and nothing is written to disk. Before it is used its picture is
// compared with the mesh's from directions it was not baked from. A mesh it does
// not do justice, such as a bare tree or a lattice, is refused and keeps its
// coarsest mesh, unless that one is further from the finest than the impostor is. A
// refused plant whose shade is still right casts that shade from its atlas where the
// sun's maps are coarse.
//
// Plants (`FoliageDevice`) and parts (`PartImpostors`) ask for their atlases
// here, and the `impostors` node does the baking.
//
// @tier L12 · client

#include "RendererAccess.hpp"

#include <engine/render/resources/MeshTable.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	// Pixels along a view's side, and views along an atlas's, as in
	// `impostor-common.glsl`.
	inline constexpr uint32_t IMPOSTOR_TILE = 64;
	inline constexpr uint32_t IMPOSTOR_VIEWS = 16;
	// Mips of an atlas. The last has tiles of four pixels.
	inline constexpr uint32_t IMPOSTOR_LEVELS = 5;
	// How many times finer than the atlas a view is drawn before it is averaged.
	inline constexpr uint32_t IMPOSTOR_SAMPLES = 4;
	// The most atlases at once: 256 MiB of them.
	inline constexpr size_t MAXIMUM_IMPOSTORS = 16;

	// Triangles a frame may draw to make one, which any device fast enough for this
	// engine does in under 2 ms. One view of a larger mesh is drawn whole.
	inline constexpr uint64_t IMPOSTOR_FRAME_TRIANGLES = 1'000'000;
	// Vertices a frame may read to find a mesh's box, a small share of a millisecond.
	inline constexpr size_t IMPOSTOR_FRAME_VERTICES = 100'000;

	// Views of a mesh a frame draws, of the `left` that are still wanted.
	uint32_t ImpostorViewsAFrame(uint64_t triangles, uint32_t left);

	// How well an impostor matched its mesh.
	struct ImpostorMatch {
		// The area both outlines cover, over the area either does.
		float Outline = 0.0f;
		// The same of the view it is lowest in.
		float Worst = 0.0f;
		// How far apart the colours are where both cover, in blocks of four pixels
		// a side, from 0 to 1. A bright mesh and a dark one of one shape have the
		// same `Outline`, so holes are counted there alone.
		float Colour = 1.0f;
		// How much of the mesh's shade is missing or lies elsewhere, when blocks of
		// four pixels a side are as fine as a shadow shows: 0 for none of it. Small
		// holes and thin twigs that moved within a block do not count.
		float Shade = 1.0f;
		// The same of the view it is highest in.
		float WorstShade = 1.0f;
		// The area the impostor covers over the area the mesh does, gaps within a pixel left
		// out. An impostor that closes the holes of an airy crown is well above one.
		float Cover = 0.0f;
	};

	// Compares two pictures stored as an atlas stores colour, four bytes a pixel.
	// Each holds square views side by side.
	ImpostorMatch CompareImpostor(
		std::span<const uint8_t> mesh, std::span<const uint8_t> impostor, uint32_t width, uint32_t height
	);

	// Whether a match is good enough to show. The limits stand between the shapes
	// `ImpostorPicture.cpp` measures: a leafy tree passes, a bare one misses the
	// outline, and a lattice tower misses the colour.
	bool AcceptsImpostor(const ImpostorMatch &match);

	// Whether an impostor does its mesh no less justice than the coarser mesh it takes over
	// from, both compared with the finest.
	bool ReplacesMesh(const ImpostorMatch &impostor, const ImpostorMatch &coarse);

	// Whether a match is good enough to cast the shade of its mesh where a sun map
	// is coarse, though it may not be shown.
	bool AcceptsImpostorShade(const ImpostorMatch &match);

	// One view: the way to its flat eye, and its picture's right and up.
	struct ImpostorAxes {
		glm::vec3 Right{1.0f, 0.0f, 0.0f}, Up{0.0f, 1.0f, 0.0f}, Direction{0.0f, 0.0f, 1.0f};
	};

	// Where a camera or a sun map looks from: the point, with one in w, or the way
	// to a flat eye with nought.
	glm::vec4 ImpostorEye(const glm::mat4 &viewProjection);

	// The view at a place on the atlas, in tiles.
	ImpostorAxes ImpostorAxesAt(glm::vec2 place);

	// What squeezes a mesh into the atlas's space: its middle, and the half box
	// that puts its furthest vertex one away.
	struct ImpostorBox {
		glm::vec3 Centre{0.0f};
		glm::vec3 Half{1.0f};
	};
	// Finds it, some vertices at a time.
	struct ImpostorBoxReader {
		ImpostorBox Box;

		// Looks at up to `most` more vertices of a mesh, which stays the same until this
		// says that `Box` is right.
		bool Read(const MeshTable &meshes, const MeshEntry &mesh, size_t most);

	  private:
		size_t Next = 0;
		// Of the furthest vertex so far, squared.
		float Furthest = 0.0f;
	};

	// From the mesh to the clip space of a view's own tile.
	glm::mat4 ImpostorClip(const ImpostorBox &box, const ImpostorAxes &axes);

	// One baked mesh.
	struct ImpostorAtlas {
		SDL_GPUTexture *Colour = nullptr;
		SDL_GPUTexture *Surface = nullptr;
		SDL_GPUTexture *Traits = nullptr;
		ImpostorBox Box;
		// The library's frame that last drew into it, which may be while it is shown.
		uint64_t Revision = 0;
	};

	// A mesh something wants an impostor of, with the look it has.
	struct ImpostorSubject {
		// What tells it from every other.
		uint64_t Key = 0;
		// What it is made of. Another recipe bakes it again.
		uint64_t Recipe = 0;
		const MeshEntry *Mesh = nullptr;
		// Triangles a frame it would save. The most saved is baked first, and takes the place
		// of what saves less than half of that.
		double Worth = 0.0;
		// Draws every view of the span, the first in the column given and each in the
		// next one of the open pass (`ImpostorColumn`), and binds all it needs. False
		// when it could not.
		using Drawer = std::function<bool(
			SDL_GPUCommandBuffer *,
			SDL_GPURenderPass *,
			const ImpostorBox &,
			std::span<const ImpostorAxes>,
			uint32_t
		)>;
		Drawer Draw;
		// The same of the coarser mesh that is drawn where no impostor is, if there is one.
		Drawer DrawCoarse;
	};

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
		void KeepShade(uint64_t key);

		// Asks for an atlas, unless there is one of this recipe or it was refused.
		// `Draw` is only called before the next `Begin`.
		void Want(ImpostorSubject subject);

		// Whether `Step` has something to do.
		bool Pending() const;

		// Does the frame's share of the work: some views of a row, or of the check of
		// a whole atlas. Outside any pass.
		void Step(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);

		// Says whether a command buffer `Step` recorded into reached the device.
		void Submitted(const void *command, bool reached);

		// Binds an atlas's three images at the first three fragment slots.
		void Bind(SDL_GPURenderPass *pass, const ImpostorAtlas &atlas) const;

		// Changes every frame while something is being baked, and zero otherwise,
		// so a still picture is drawn again until its impostors are done. What has no
		// place left does not count.
		uint64_t WorkSignature() const;

		// For panels and tests.
		//@{
		size_t Ready() const;
		size_t Refused() const;
		size_t Held() const;
		// Bytes of the atlases, and of what a bake needs beside them.
		uint64_t Bytes() const;
		uint64_t WorkBytes() const;
		// Triangles the last `Step` that drew anything drew.
		uint64_t WorkTriangles() const {
			return Drawn;
		}
		// The last check of a key, if it has had one.
		const ImpostorMatch *MatchOf(uint64_t key) const;
		//@}

		void Release(SDL_GPUDevice *device);

	  private:
		enum class Stage : uint8_t {
			// Rows are being drawn.
			Baking,
			// The whole atlas is compared with its mesh.
			Checking,
			Accepted,
			Refused,
		};
		struct Entry {
			ImpostorAtlas Atlas;
			Stage State = Stage::Baking;
			// Whether it has passed, and is shown while it is baked again.
			bool Shown = false;
			// Whether it was refused and still casts shade.
			bool Shades = false;
			// What it was baked from.
			uint64_t Recipe = 0;
			uint64_t Mesh = 0;
			uint64_t Used = 0;
			// The last frame a coarse sun map drew it, or zero.
			uint64_t Shaded = 0;
			// The most triangles it saved of late, and the frame it did.
			double Worth = 0.0;
			uint64_t WorthAt = 0;
			// Whether its place goes to another when the next view begins.
			bool Yields = false;
			// The frame its last bake ended.
			uint64_t Settled = 0;
			ImpostorMatch Match;
		};

		bool Load(RendererAccess::Impl &state);
		bool LoadWork(RendererAccess::Impl &state);
		void ReleaseWork(SDL_GPUDevice *device);
		// Whether every place is taken by an atlas this frame uses.
		bool Full() const;
		// Has an atlas that saves far less than a subject would leave its place, from the
		// next view on. False when none does.
		bool Yield(const ImpostorSubject &subject);
		// Makes room for one more atlas, unless it is full.
		bool Room(SDL_GPUDevice *device);
		// Draws the next views of a row, and averages it down to tiles after the last.
		bool DrawRow(
			SDL_GPUCommandBuffer *command,
			const ImpostorSubject &subject,
			const ImpostorSubject::Drawer &draw,
			const ImpostorBox &box,
			std::span<const ImpostorAxes> axes
		);
		bool Bake(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, const ImpostorSubject &subject);
		bool Check(SDL_GPUCommandBuffer *command, const ImpostorSubject &subject);
		// Reads a drawn check back, without waiting for the device.
		void Settle(RendererAccess::Impl &state);
		void Abandon();
		// To the start of a bake.
		void Rewind();
		// Ends the bake in hand with what its check found, of the impostor and of the coarser
		// mesh. Images nobody will see are released when the next view begins, because this
		// one may still draw them.
		void Answer(const ImpostorMatch &match, const ImpostorMatch &coarse = {});
		static void DropAtlas(SDL_GPUDevice *device, ImpostorAtlas &atlas);

		std::unordered_map<uint64_t, Entry> Entries;
		std::vector<ImpostorSubject> Wanted;
		// Whether what is wanted cannot be made while the view stays as it is: every
		// place is in use, or the device has no way to bake.
		bool Stuck = false;
		uint64_t Frame = 0;
		// The frame `Step` last worked in: once a frame, however many views.
		uint64_t Worked = 0;

		// The one being made, by key, or zero.
		uint64_t Making = 0;
		uint32_t Row = 0;
		// Views of the row in hand that are drawn.
		uint32_t Column = 0;
		// Whether the check in hand has the picture of a coarser mesh too, and whether all of
		// it is drawn.
		bool Beside = false, Checked = false;
		ImpostorBoxReader Reader;
		bool Boxed = false;
		uint64_t Drawn = 0;
		uint64_t MadeAt = 0;
		// The command buffer the last step was recorded into, until it is known to
		// have been submitted.
		const void *Recorded = nullptr;

		SDL_GPUGraphicsPipeline *CheckPipeline = nullptr;
		SDL_GPUSampler *Clamp = nullptr;
		bool Tried = false;

		// One row of views drawn large, kept while there is something to bake.
		std::array<SDL_GPUTexture *, 3> RowImages{};
		SDL_GPUTexture *RowDepth = nullptr;
		// The check's three pictures, and where they are read back.
		SDL_GPUTexture *MeshPicture = nullptr, *ImpostorPicture = nullptr, *CoarsePicture = nullptr;
		SDL_GPUTransferBuffer *Readback = nullptr;
		SDL_GPUFence *Fence = nullptr;
	};

	void ReleaseImpostors(RendererAccess::Impl &state);
	uint64_t ImpostorWorkSignature(const RendererAccess::Impl &state);
}

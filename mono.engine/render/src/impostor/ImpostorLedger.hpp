#pragma once

// What is asked of `ImpostorLibrary` and what it holds: which meshes have an atlas, which
// one is made next and which one gives way. It touches no device, so a test can walk through
// thousands of frames.
//
// An atlas belongs to what its picture shows and not to who asked for it. Two worlds that
// grew the same tree share one, and so does a mesh that was streamed out and came back under
// another name. A mesh is therefore read once, a piece a frame, before it is baked.
//
// @tier L12 · client

#include "impostor/ImpostorMesh.hpp"

#include <engine/render/resources/MeshTable.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	// The most video memory all atlases take, and how many of them that is where the device
	// reads blocks (`ImpostorLibrary::Packs`). Where it does not it is a quarter as many.
	inline constexpr uint64_t IMPOSTOR_BUDGET = 320ull << 20;
	inline constexpr size_t MAXIMUM_IMPOSTORS = 80;
	// Vertices a frame may read to know a mesh, a small share of a millisecond.
	inline constexpr size_t IMPOSTOR_FRAME_VERTICES = 16'384;
	// Frames nobody has to show an atlas for before another may have its place. Every panel
	// of Studio is a frame of its own, so one frame says nothing about the panel beside it.
	inline constexpr uint64_t IMPOSTOR_IDLE_FRAMES = 8;
	// Frames an atlas has to be shown for to be worth its bake. In a wood one saves about as
	// much in 70 frames as its bake costs, and in smaller scenes less in each.
	inline constexpr uint64_t IMPOSTOR_PAYS_FRAMES = 240;
	// Frames after a bake before other textures may start one.
	inline constexpr uint64_t IMPOSTOR_REST_FRAMES = 120;
	// Frames a mesh that changed has to stand still before it is read again, twice as many
	// with each change up to the second, so a mesh that moves by itself is left alone.
	inline constexpr uint64_t IMPOSTOR_STILL_FRAMES = 8, IMPOSTOR_MOST_STILL_FRAMES = 480;
	// Frames an atlas outlives the last map that drew its shade, when it is for that alone.
	inline constexpr uint64_t IMPOSTOR_SHADE_FRAMES = 240;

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
		// What the atlas's `Thin` has to be for that.
		float Thin = 0.0f;
	};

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

	// One baked mesh.
	struct ImpostorAtlas {
		SDL_GPUTexture *Colour = nullptr;
		SDL_GPUTexture *Surface = nullptr;
		SDL_GPUTexture *Traits = nullptr;
		ImpostorBox Box;
		// How much of what is thinner than half a pixel is drawn, so that twigs keep their area:
		// `ImpostorThin`.
		float Thin = 0.0f;
		// The library's frame that last drew into it, which may be while it is shown.
		uint64_t Revision = 0;
	};

	// A mesh something wants an impostor of, with the look it has.
	struct ImpostorSubject {
		// What the one that asks knows it by. One key has one mesh at a time.
		uint64_t Key = 0;
		// All its picture shows apart from the mesh: which textures it wears, and the colours
		// and cut-outs that are baked in.
		uint64_t Look = 0;
		// What those textures hold. Another recipe bakes it again. How much detail of them is
		// on the device is `Blurred` and not in here, or it would be baked with every level
		// that streams in and out.
		uint64_t Recipe = 0;
		// Whether one of its textures is there in less detail than a view of the atlas can
		// show. It is baked once more when that is over.
		bool Blurred = false;
		const MeshEntry *Mesh = nullptr;
		// Triangles a frame it would save. The most saved is baked first, and takes the place
		// of what saves far less.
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

	class ImpostorLedger {
	  public:
		enum class Stage : uint8_t {
			// Rows are being drawn.
			Baking,
			// The whole atlas is compared with its mesh.
			Checking,
			Accepted,
			Refused,
		};
		// One look of one mesh. It is remembered when its atlas is gone, so what is known of
		// it is never found out twice.
		struct Entry {
			ImpostorAtlas Atlas;
			Stage State = Stage::Baking;
			// Whether it has one of the places.
			bool Held = false;
			// Whether it has passed, and is shown while it is baked again.
			bool Shown = false;
			// Whether it was refused and still casts shade.
			bool Shades = false;
			// Whether `Match` and `Passed` are of this recipe.
			bool Judged = false, Passed = false;
			// What it was baked from.
			uint64_t Recipe = 0;
			bool Blurred = false;
			// Whether that was made up for, which is done once and not whenever a level goes
			// and comes back.
			bool Sharpened = false;
			uint64_t Used = 0;
			// Since when it has been asked for without a pause.
			uint64_t Since = 0;
			// Frames it was shown or cast shade in since it got its place.
			uint64_t Served = 0;
			// Whether its place was taken from it.
			bool Lost = false;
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

		// Says how many atlases there is room for. Those over it go as others are wanted.
		void Offer(size_t places) {
			Places = places;
		}
		size_t Offered() const {
			return Places;
		}

		// Starts a view, dropping what the last one wanted.
		void Begin(uint64_t frame);

		// The finished atlas of a key, or null. One made from another recipe is
		// still shown while its mesh is the same.
		//
		// @param mesh `MeshEntry::Revision`.
		const ImpostorAtlas *Find(uint64_t key, uint64_t mesh);

		// The atlas of a key that may cast shade and not be shown, or null.
		const ImpostorAtlas *FindShade(uint64_t key, uint64_t mesh);

		// Says that a coarse sun map of this frame draws a key. Only then is an atlas
		// kept for shade alone, and one that goes without for a while is released.
		// Comes before `Want`.
		void KeepShade(uint64_t key);

		// Asks for an atlas, unless there is one of this recipe or it was refused.
		void Want(ImpostorSubject subject);

		// Says that this view has more to want as soon as it can.
		void Await() {
			Resting = true;
		}

		// Reads some more of the mesh that is worth the most, once a frame.
		void Read(const MeshTable &meshes);

		// Leaves out what has no chance of a place now.
		//
		// @return Whether anything is left to be baked.
		bool Sift();

		// What to work on in this frame, after `Sift`. No subject means that nothing can be
		// done.
		struct Turn {
			const ImpostorSubject *Subject = nullptr;
			Entry *Of = nullptr;
			// Whether it starts from its first row.
			bool Fresh = false;
		};
		Turn Next();

		// The one being made, or null.
		Entry *Making();
		// Ends the bake in hand with what was found of it the last time, or with nothing
		// where it could not be made.
		//@{
		void Answer();
		void Fail();
		//@}

		// Its check is drawn and only has to be compared, which takes some frames. The next can
		// be made meanwhile. Only one is compared at a time.
		void Judge();
		// The one being compared, or null.
		Entry *Judging();
		// Ends that with what was found, of the impostor and of the coarser mesh.
		void Answer(const ImpostorMatch &match, const ImpostorMatch &coarse);
		// What was drawn of it is lost, so it is made again whenever something wants it.
		void Forget();
		// To the start of the bake in hand, whenever something wants it again.
		void Abandon();
		// Says that this device cannot bake at all.
		void Stick() {
			Stuck = true;
		}

		// The atlases whose places were given up since the last call. Nothing shows them from
		// the next command on.
		std::vector<ImpostorAtlas> TakeDropped();
		// Drops all of them.
		void Clear();

		bool Pending() const {
			return !Wanted.empty() || !Unread.empty() || MakingPlace != 0 || JudgedPlace != 0 || Resting;
		}
		// Changes every frame while something is to be made that can be, or was in the view
		// before, and zero otherwise. A still picture is only drawn again when this is another,
		// and what it waits for has to be asked for by a picture that is drawn.
		uint64_t WorkSignature() const;

		size_t Ready() const;
		size_t Refused() const;
		size_t Held() const;
		// Of the looks this view asked for, how many have an atlas that is shown, and how many wait
		// for one, be it for their turn or for a place.
		//@{
		size_t Showing() const;
		size_t Without() const;
		//@}
		// Of a key that has had a check, or null.
		const ImpostorMatch *MatchOf(uint64_t key) const;

	  private:
		// What a key stood for the last time.
		struct Source {
			// `MeshEntry::Revision`, and since when.
			uint64_t Mesh = 0, Since = 0;
			// Frames it has to stand still before it is read. None the first time.
			uint64_t Patience = 0;
			uint64_t Used = 0;
			ImpostorMeshReader Reader;
			bool Known = false;
			// Its entry, once it was wanted.
			uint64_t Place = 0;
		};
		struct Reading {
			uint64_t Key = 0;
			const MeshEntry *Mesh = nullptr;
			double Worth = 0.0;
		};
		// Since when a place is waited for, and the last frame it was.
		struct Waiting {
			uint64_t From = 0, Last = 0;
		};
		struct Asked {
			uint64_t Place = 0;
			ImpostorBox Box;
			ImpostorSubject Subject;
		};

		Entry *EntryOf(uint64_t key, uint64_t mesh);
		// Notes that this frame asks for an entry.
		void Touch(Entry &entry);
		// Whether one that lost its place may ask for another already. If it was hardly shown
		// before it did, the next bake would be as much in vain: when one turns among more
		// looks than there are places, each would take the place of the one that comes into
		// view next, for ever. It waits in view for as long as a bake takes to pay.
		bool MayReturn(const Entry &entry) const;
		// Whether something this view asked for needs another frame.
		bool Working() const;
		// Whether it is only wanted for its shade, which it is known to be good for.
		bool ForShade(const Asked &asked) const;
		// What an atlas saves, less the longer nothing asked for it.
		double Saves(const Entry &entry) const;
		// Whether some atlas was not used in this very frame.
		bool AnyIdle() const;
		void Drop(Entry &entry);
		// Makes room for one more atlas, unless all of them were used of late.
		bool Room();
		// Waits for a place, or has one that is worth far less left from the next view on.
		void WaitFor(const Asked &asked);
		void End(Entry &entry);
		// Lets go of the bake in hand. This view asked for it before it was done, and that is no
		// longer wanted.
		uint64_t Release();

		size_t Places = MAXIMUM_IMPOSTORS;
		std::unordered_map<uint64_t, Source> Sources;
		std::unordered_map<uint64_t, Entry> Entries;
		std::unordered_map<uint64_t, Waiting> Waits;
		std::vector<Asked> Wanted;
		std::vector<Reading> Unread;
		std::vector<ImpostorAtlas> Dropped;
		// Whether what is wanted cannot be made while the view stays as it is.
		bool Stuck = false;
		// Whether something is wanted that only time is missing for, such as a mesh that changed a
		// moment ago.
		bool Resting = false;
		// How many this view wants that may not ask for a place yet.
		size_t Barred = 0;
		// Whether an atlas that was there already was only found once it was wanted, so that
		// what is drawn of this view does not show it yet.
		bool Found = false;
		// Whether all places were taken when this view began.
		bool Full = false;
		uint64_t Frame = 0, ReadAt = 0, MadeAt = 0;
		// The frame of the last view that left something to do.
		uint64_t WorkedAt = 0;
		// The one being made and the one being compared, or zero.
		uint64_t MakingPlace = 0, JudgedPlace = 0;
	};
}

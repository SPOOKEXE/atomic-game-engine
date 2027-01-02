#pragma once

// Which content a world is actually asking for.
//
// **Requesting by kind stopped working the moment a store got large, and it
// failed twice in two different ways.**
//
// The first was textures. `render::TextureTable::MAXIMUM_BYTES` is 512 MB - a
// bound on device memory reachable from content - and an uncompressed 1K sheet
// is four megabytes, so a store of 1,637 of them spends the ceiling after about
// a hundred and forty. The rest were refused in *manifest* order, which has
// nothing to do with what a scene names, so the texture somebody asked for was
// usually among the refused and the only trace was 1,463 identical warnings in a
// log nobody reads.
//
// The second was everything else, and it is worse because it is not a ceiling
// but a stall. **The unit that travels is a bundle**, not an asset - `delivery/
// Client.hpp` says so, and it is the right design: per-asset requests would be
// thousands of round trips. It means asking for one mesh fetches the bundle
// carrying it. Asking for *every* mesh and material by kind therefore asks for
// essentially every bundle in the store, and `AssetClient::Pump` resolves,
// fetches, verifies and decompresses all of it **synchronously**, because the
// same header forbids a background thread: a completion that arrived at a moment
// scheduling chose would be a desync. On this repository's own store that is
// 6.9 GB through one function on the frame the editor opens.
//
// So: **nothing is fetched by kind. A world names it or it is not fetched.**
// That is the shape `ROADMAP.md` v0.11's streaming wants anyway - this is the
// same question asked per world rather than per view - and it is what makes a
// store with a hundred thousand assets behave like one with ten.
//
// ## Asynchrony, and what it can mean here
//
// It cannot mean a thread. What it means is that the *asking* is spread: a
// caller issues a bounded number of new requests per pump, so a scene naming
// five hundred assets becomes five hundred assets arriving over several seconds
// rather than one frame that never ends. The collection below is idempotent, so
// a caller re-runs it and picks up where it left off with no queue of its own to
// keep in step.
//
// `WantedContentRevision` says when there is something new to collect, and both the
// client and Studio ask it on every frame.
//
// @tier L13 · client

#include <engine/core/Name.hpp>

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace client {
	// Registers what a world keeps of its names. `RegisterClientComponents` calls it,
	// because the component table is closed before the first world is drawn.
	void RegisterContentDemand();

	// A number that moves when the names a world mentions do, and only then.
	//
	// The names of every row are kept with the world and brought up to date from the
	// rows that moved, so a material whose parameter is animated, a graph whose input
	// moves and a part that comes or goes with a mesh others wear leave it alone. No
	// two worlds of a process ever answer the same number.
	uint64_t WantedContentRevision(engine::ecs::Store &store);

	// How many rows were read for that since the world was made. For tests and
	// benchmarks.
	uint64_t ContentRowsRead(const engine::ecs::Store &store);

	// Whether a name is of something this process or one of its worlds makes itself: a
	// built-in, an editable mesh or image, a render camera's picture.
	//
	// No source has one, so asking for it is a request that fails and a place in the
	// queue that real content waits behind. A world with vegetation names thousands.
	bool IsMadeHere(std::string_view name);

	// Appends every content name the world currently mentions.
	//
	// **Every place content can be named, and the list is the point.** Missing
	// one is a class of asset that never loads while everything else does, which
	// reads as that asset being broken rather than as a name nobody asked for:
	//
	//   * `scene::Visual::Mesh` - a `MeshPart`'s geometry.
	//   * `scene::SurfaceAppearance::ColourMap` - a part's texture, and the
	//     field an `.amat` asset's *sheet* resolves into, so that is covered by
	//     this row rather than by one of its own.
	//   * `scene::MaterialRef` - the asset a `Material` names, and the maps and
	//     shader textures set on the instance, asked for before a part wears it.
	//   * `scene::Sound::SoundId` - and audio is here rather than by kind
	//     because one of this store's own files is a six-minute MP3 that costs a
	//     decode on arrival.
	//   * `gui::Picture::Image` - an `ImageLabel`.
	//   * `effects::ParticleEmitter::Texture`, plus Beam, Trail, Decal and
	//     Texture images.
	//
	// **A mesh's own sheets are not here**, and cannot be: `Submesh::Texture`
	// lives inside the mesh file, so the name is not known until the mesh has
	// arrived. A caller asks for those when it registers the mesh, which is the
	// one point where they are readable.
	//
	// **A material's colour map is not here either, and for a different
	// reason.** It is named inside the `.amat`, and it reaches a part through
	// `scene::ResolveMaterials`, which writes it into `SurfaceAppearance::
	// ColourMap` - a field this already reads. So the indirection needs no
	// special case: the next pump asks for the sheets of the materials something
	// is actually made of. Asking on arrival instead is requesting by kind again
	// one step later, which is how it was written the first time.
	//
	// **A mutable store**, because the names are brought up to date first and are
	// kept with the world.
	//
	// @param store The world to read.
	// @param out   Appended to. A name already present is not appended again, so
	//              every emitter and every viewport reuses one asset request.
	void CollectWantedContent(engine::ecs::Store &store, std::vector<engine::core::Name> &out);

	// Tells a world which of the maps that its planets wait for will never come, so that they
	// become what they are without one. A world that follows a server waits all the same.
	//
	// @param never   Names no source had, or whose file could not be read.
	// @param sources Whether there is a source, or may be one, for what does not ship with the
	//                program.
	void RefusePlanetMaps(engine::ecs::Store &store, std::span<const engine::core::Name> never, bool sources);
}

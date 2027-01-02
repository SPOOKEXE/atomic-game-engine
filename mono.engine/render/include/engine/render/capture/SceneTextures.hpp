#pragma once

// What a renderer's offscreen scene and graph textures hold: the drawn
// rectangle of each, retained low-rate previews of graph images, and named
// copies of a scene slot that outlive it.
//
//     const SceneExtent extent = render::SceneTextureExtent(renderer, slot);
//     render::RefreshResourcePreview(renderer, pipeline, resource, slot);
//     const float aspect = render::ResourcePreviewAspect(renderer, pipeline, resource, slot);
//     render::CaptureSceneTexture(renderer, slot, core::Name("thumb"));
//
// @tier L12 · client

#include <engine/core/Name.hpp>

#include <cstddef>

namespace engine::render {

	class Renderer;
	struct SceneExtent;

	// Requests a coarse retained copy of a graph image. The renderer refreshes
	// it after the graph has produced every stage, so an editor may display it
	// at a lower rate without the live target changing underneath the panel.
	// Spectrum reversal changes only this copy and maps each displayed colour
	// channel from n to 255 - n.
	//
	// @param pipeline        The installed graph that owns the image.
	// @param resource        The graph image to retain.
	// @param slot            The viewport that produced it.
	// @param reverseSpectrum Whether to reverse its displayed RGB spectrum.
	void RefreshResourcePreview(
		Renderer &renderer,
		core::Name pipeline,
		core::Name resource,
		size_t slot = 0,
		bool reverseSpectrum = false
	);

	// How wide the copy `ResourcePreviewTexture` returns is against its height.
	//
	// **A preview keeps the resource's own shape**, capped at 256 on its
	// long side, so a full-screen target's preview is as wide as the screen
	// - and a caller that drew it into a square slot squashed it. The
	// render pipeline canvas is such a caller; it hands this to
	// `angview::View::NodeImages` as the picture's aspect.
	//
	// @param pipeline The installed graph that owns the image.
	// @param resource The graph image.
	// @param slot     The viewport that produced it.
	// @return Width over height, or 0 when there is no such preview.
	float ResourcePreviewAspect(
		const Renderer &renderer, core::Name pipeline, core::Name resource, size_t slot = 0
	);

	// Keeps a copy of what a scene slot currently holds, under a name.
	//
	// **A slot is scratch and this is how a picture outlives it.** There are
	// a handful of slots and they are drawn into on rotation, so whatever is
	// in one is gone within a few frames - which is why the studio's mesh
	// preview could only ever show the row under the cursor. A captured copy
	// is an ordinary entry in the texture table: `TextureHandle` returns it,
	// `DropTexture` releases it, and a list can draw a hundred of them.
	//
	// **The drawn rectangle, not the allocation.** A target is rounded up to
	// a block, so the copy is `SceneTextureExtent`'s rectangle and samples
	// whole - a consumer needs the handle and nothing else, which is the
	// coupling this exists to end.
	//
	// **Costs device memory that nothing reclaims on its own.** Each capture
	// is four bytes a texel against `TextureTable::MAXIMUM_BYTES`, so a
	// caller building them per row owes an eviction policy; the studio's
	// thumbnail cache is one.
	//
	// @param slot The slot to copy. Must have been drawn into.
	// @param name The name to publish the copy under. Replaces one already
	//             there, releasing it.
	// @return `false` for a slot never drawn into, an invalid name, or a
	//         texture table with no room.
	// @since v0.10
	bool CaptureSceneTexture(Renderer &renderer, size_t slot, const core::Name &name);

	// The bit that stands for a published picture where several are told of together. Two
	// may share one, and then a change to either counts for both.
	inline uint64_t CameraPictureMark(core::Name name) {
		return uint64_t(1) << (name.Id() % 64);
	}

	// Publishes what a scene slot currently holds as an ordinary sRGB colour
	// texture, so a material, a decal and an interface image all read it as they
	// would an uploaded picture.
	//
	// A second publication under one name and size writes the texture in place,
	// so a handle a draw list already resolved stays good. One of another size
	// replaces it and releases the old texture at the top of the next frame.
	//
	// @param slot   The slot to copy. Must have been drawn into.
	// @param name   The texture name.
	// @param owner  The residency namespace, the world's for a world-owned name.
	// @param opaque Writes full alpha over the whole picture.
	// @return `false` for a slot never drawn into, an invalid name, a full
	//         texture table, or a device with no publication pipeline.
	bool PublishSceneTexture(
		Renderer &renderer, size_t slot, const core::Name &name, core::Name owner, bool opaque
	);

	// Which corner of that slot's texture the world is in.
	//
	// **It describes the texture `SceneTexture` returns right now**, which
	// is the one an interface recording a bind right now will sample - so
	// the two are read together and stay a matched pair through a resize.
	// On the frame a target is reallocated the interface binds the outgoing
	// texture, and this reports the outgoing texture's rectangle with it.
	//
	// While a panel is merely being dragged the allocation does not change,
	// so this trails the rectangle the frame is about to draw by one frame's
	// worth of drag - under a pixel of scale, against a whole stale frame
	// stretched to the wrong shape before targets were allocated in blocks.
	// See `SceneExtent`.
	//
	// @param slot Which offscreen target to ask about.
	// @return The drawn fraction, or the whole texture when that slot has
	//         never been drawn into.
	SceneExtent SceneTextureExtent(const Renderer &renderer, size_t slot = 0);

	// Gives back every image a scene slot holds: its target, the pictures kept of
	// it and the images its graph drew. For a view that is out of sight. The next
	// one drawn into the slot starts as the first did, so the caller has to ask
	// for all of it.
	//
	// @return `false` while a picture of it is still on its way, to be asked again.
	// @since v0.28
	bool ReleaseSceneImages(Renderer &renderer, size_t slot);

	// The drawn fraction of `ResourceTexture`, including half-resolution
	// resources such as ambient occlusion.
	SceneExtent ResourceTextureExtent(const Renderer &renderer, core::Name resource, size_t slot = 0);
}

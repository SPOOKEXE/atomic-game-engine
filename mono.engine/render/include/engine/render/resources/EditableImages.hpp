#pragma once

// From `scene::EditableImage`'s raw pixels to `render::TextureTable`, the
// conversion `scene` cannot make itself.
//
// **`EditableMeshUploader`'s exact shape, one dimension down.** The render
// module already owns both device tables and is the lowest client-tier layer
// allowed to combine scene rows with baked asset layouts.
//
// @tier L12 · client

#include <engine/core/Name.hpp>

#include <cstddef>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::assets {
	struct TextureData;
}

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	class Renderer;
}

namespace engine::scene {
	struct EditableImage;
}

namespace engine::render {
	// Editable pixels currently use native RGBA8 storage. Keeping this result
	// explicit prevents compact policies from silently changing channel interpretation.
	enum class EditableImagePackingSupport : uint8_t {
		NativeRGBA8,
		UnsupportedFormat,
		UnsupportedAttributes,
	};

	// Reports whether TextureTable can upload this image without changing its packing.
	EditableImagePackingSupport EditableImagePackingSupportOf(const engine::scene::EditableImage &image);

	// Copies the raw pixel buffer with the format matching its RGB interpretation.
	//
	// **Free and device-free**, `BuildMeshData`'s own reason: the
	// layouts already agree byte for byte, so this is a copy rather than a
	// conversion, and it is the half worth testing without a GPU.
	//
	// @param image The world's own copy.
	// @return The converted texture. Always valid for a genuine
	//         `scene::EditableImage`, whose own doors keep `Pixels.size()`
	//         equal to `Width * Height * 4` at every return.
	// @since v0.18
	engine::assets::TextureData BuildTextureData(const engine::scene::EditableImage &image);

	// Uploads editable images whose pixels, packing or RGB storage intent changed.
	//
	// @since v0.18
	class EditableImageUploader {
	  public:
		// Walks every `EditableImage` and uploads whichever have changed.
		//
		// The owner scopes the generated content names as well as upload tracking.
		// Use distinct owners for worlds whose editable entity handles can collide.
		// An image whose entity is gone leaves the device at the next look at the names of
		// the world, once no instance has a property that still names it.
		// An image the renderer refuses, for example because the texture table is
		// full, is not offered again until its pixels, packing or space change.
		//
		// While the renderer streams textures, one call uploads at most its
		// per-frame streaming bytes (always at least one image), so a scene that
		// creates a hundred 4096-square images fills in over the next frames
		// instead of stalling one frame for seconds. The images left over go
		// first on the next call.
		//
		// @param store    The world being drawn.
		// @param renderer The device to upload to.
		// @param owner The residency namespace for generated content names.
		// @return How many textures were built and handed to the renderer.
		size_t Refresh(engine::ecs::Store &store, engine::render::Renderer &renderer, core::Name owner = {});

		// Forget device upload stamps when a world or residency owner retires.
		// This does not release resources; Renderer owns their lifetime.
		void ForgetWorld(uint64_t identity);
		// Forgets upload stamps for one residency owner without releasing textures.
		void ForgetOwner(core::Name owner);

		// The names of a world are read only while an image is gone and still on the
		// device, and then every `NAMES_EVERY` refreshes, or one refresh for each
		// `NAMES_SHARE` entities where that is more. A large world costs no more a frame.
		static constexpr size_t NAMES_EVERY = 32;
		static constexpr size_t NAMES_SHARE = 100;

	  private:
		struct UploadScope;
		// Takes the images that are gone and named by nothing off the device, then notes
		// those gone since. `live` is how many noted images the world still has.
		void ReleaseGone(UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, size_t live);

		struct UploadScope {
			uint64_t World = 0;
			core::Name Owner;
			// Source edits and policies that determine the resident texture.
			struct Revision {
				// Editable pixel revision last uploaded.
				uint32_t Image = 0;
				// Image packing policy revision last uploaded.
				uint32_t Packing = 0;
				// Sampling intent also determines the resident texture format.
				uint8_t Space = 0;
				// What it was uploaded as, to take it back once its entity is gone.
				core::Name Name;

				// Compares the pixel, packing and sampling intent stamp.
				bool operator==(const Revision &other) const {
					return Image == other.Image && Packing == other.Packing && Space == other.Space;
				}
			};
			std::unordered_map<uint64_t, Revision> Revisions;
			// Entities whose changed image did not fit the last call's budget.
			std::unordered_set<uint64_t> Waiting;
			// Entities that are gone with their images still on the device.
			std::vector<std::pair<uint64_t, core::Name>> Gone;
			// Refreshes since the world's names were last looked at.
			size_t SinceNames = 0;
		};
		std::vector<UploadScope> Scopes;
	};
}

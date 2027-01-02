#pragma once

// The bytes of painted masks. A file and a peer are both untrusted, so reading
// checks everything the rest of the mask code relies on.

#include <engine/scene/SurfaceMasks.hpp>

#include <string>

namespace engine::core {
	class ByteReader;
	class ByteWriter;
}

namespace engine::scene::detail {
	// The longest name a mask has, in bytes of text.
	inline constexpr size_t MAXIMUM_MASK_NAME = 128;

	// Whether a name can be a mask's: valid, and not longer than that.
	bool IsMaskName(const core::Name &mask);

	// Who the bytes are for.
	enum class MaskForm : uint8_t {
		// A document. It has no revisions, so the same paint is the same bytes.
		File,
		// Another process, which has to see what changed.
		Peer,
		// The changed tiles of one edit, where a bare tile is one to take away.
		Patch,
	};

	void WriteSurfaceMasks(core::ByteWriter &writer, const SurfaceMasks &masks, MaskForm form);

	// Reads what `WriteSurfaceMasks` wrote in the same form.
	//
	// @return False for bytes no writer makes, with `out` unpainted.
	bool ReadSurfaceMasks(core::ByteReader &reader, SurfaceMasks &out, MaskForm form);

	// The text of the `SurfaceMasks` property: all of an instance's paint, or the
	// tiles of a patch.
	std::string SaveMasks(const SurfaceMasks &masks);
	std::string SavePatch(const SurfaceMasks &patch);

	// Puts the tiles of a patch on an instance.
	//
	// @return False, with nothing changed on the instance, when its paint is on
	//         another grid or would not fit.
	bool ApplyMaskPatch(ecs::Store &store, ecs::Entity instance, const SurfaceMasks &patch);

	void WriteSurfaceMaskRows(core::ByteWriter &writer, const SurfaceMaskTable &table);
	bool ReadSurfaceMaskRows(core::ByteReader &reader, SurfaceMaskTable &out);
}

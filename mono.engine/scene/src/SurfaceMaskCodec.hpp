#pragma once

// The bytes of painted masks. A file and a peer are both untrusted, so reading
// checks everything the rest of the mask code relies on.

#include <engine/scene/SurfaceMasks.hpp>

namespace engine::core {
	class ByteReader;
	class ByteWriter;
}

namespace engine::scene::detail {
	// The longest name a mask has, in bytes of text.
	inline constexpr size_t MAXIMUM_MASK_NAME = 128;

	// Whether a name can be a mask's: valid, and not longer than that.
	bool IsMaskName(const core::Name &mask);

	// @param revisions Writes each layer's revision. A file leaves them out, so
	//                  the same paint is the same bytes.
	void WriteSurfaceMasks(core::ByteWriter &writer, const SurfaceMasks &masks, bool revisions);

	// Reads what `WriteSurfaceMasks` wrote with the same `revisions`.
	//
	// @return False for bytes no writer makes, with `out` unpainted.
	bool ReadSurfaceMasks(core::ByteReader &reader, SurfaceMasks &out, bool revisions);

	void WriteSurfaceMaskRows(core::ByteWriter &writer, const SurfaceMaskTable &table);
	bool ReadSurfaceMaskRows(core::ByteReader &reader, SurfaceMaskTable &out);
}

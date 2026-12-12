#pragma once

// The text form of a binary blob saved as one string property, such as an
// EditableImage's pixels or an EditableMesh's arrays.
//
// Written as `<packed prefix>` and the base64 of a zstd frame of the bytes.
// Read in that form or as `<raw prefix>` and the base64 of the bytes, the
// uncompressed form files written before the packed one still carry.

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::scene::detail {
	// `packedPrefix` and the base64 of `bytes` compressed with zstd.
	std::string EncodeSavedBlob(std::string_view packedPrefix, std::span<const std::byte> bytes);

	// The bytes of `text` in either form. False when `text` starts with neither
	// prefix, the base64 or the zstd frame is malformed, or the frame does not
	// declare its size or declares more than `limit` bytes.
	bool DecodeSavedBlob(
		std::string_view text,
		std::string_view rawPrefix,
		std::string_view packedPrefix,
		size_t limit,
		std::vector<std::byte> &out
	);
}

#include "editable/SavedBlob.hpp"

#include <engine/core/Base64.hpp>

#include <zstd.h>

namespace engine::scene::detail {
	std::string EncodeSavedBlob(std::string_view packedPrefix, std::span<const std::byte> bytes) {
		std::vector<std::byte> packed(ZSTD_compressBound(bytes.size()));
		const size_t written =
			ZSTD_compress(packed.data(), packed.size(), bytes.data(), bytes.size(), ZSTD_CLEVEL_DEFAULT);
		// Compressing into a buffer of the bound size cannot fail.
		packed.resize(ZSTD_isError(written) ? 0 : written);
		return std::string(packedPrefix) + core::EncodeBase64(packed);
	}

	bool DecodeSavedBlob(
		std::string_view text,
		std::string_view rawPrefix,
		std::string_view packedPrefix,
		size_t limit,
		std::vector<std::byte> &out
	) {
		if (text.starts_with(rawPrefix)) return core::DecodeBase64(text.substr(rawPrefix.size()), out);
		if (!text.starts_with(packedPrefix)) return false;
		std::vector<std::byte> packed;
		if (!core::DecodeBase64(text.substr(packedPrefix.size()), packed)) return false;
		// The declared size is checked before anything is allocated for it, so
		// a small document cannot ask for gigabytes.
		const unsigned long long size = ZSTD_getFrameContentSize(packed.data(), packed.size());
		if (size == ZSTD_CONTENTSIZE_UNKNOWN || size == ZSTD_CONTENTSIZE_ERROR || size > limit) return false;
		out.resize(static_cast<size_t>(size));
		const size_t read = ZSTD_decompress(out.data(), out.size(), packed.data(), packed.size());
		return !ZSTD_isError(read) && read == out.size();
	}
}

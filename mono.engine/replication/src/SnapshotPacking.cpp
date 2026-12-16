#include <engine/replication/Protocol.hpp>

#include <zstd.h>

namespace engine::replication {

	std::vector<std::byte> PackSnapshot(std::span<const std::byte> snapshot) {
		if (snapshot.empty() || snapshot.size() > MAXIMUM_SNAPSHOT_BYTES) return {};
		std::vector<std::byte> packed(ZSTD_compressBound(snapshot.size()));
		// The fastest level: a join is captured on the server's tick, and the
		// bytes that dominate one (pictures, meshes, source) shrink well at any.
		const size_t written =
			ZSTD_compress(packed.data(), packed.size(), snapshot.data(), snapshot.size(), 1);
		if (ZSTD_isError(written)) return {};
		packed.resize(written);
		return packed;
	}

	bool UnpackSnapshot(std::span<const std::byte> packed, std::vector<std::byte> &snapshot) {
		// The declared size is checked before anything is allocated for it, so a
		// small message cannot ask for gigabytes.
		const unsigned long long size = ZSTD_getFrameContentSize(packed.data(), packed.size());
		if (size == ZSTD_CONTENTSIZE_UNKNOWN || size == ZSTD_CONTENTSIZE_ERROR ||
			size > MAXIMUM_SNAPSHOT_BYTES) {
			return false;
		}
		snapshot.resize(static_cast<size_t>(size));
		const size_t read = ZSTD_decompress(snapshot.data(), snapshot.size(), packed.data(), packed.size());
		return !ZSTD_isError(read) && read == snapshot.size();
	}
}

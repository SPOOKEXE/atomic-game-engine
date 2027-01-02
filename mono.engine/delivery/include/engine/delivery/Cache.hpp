#pragma once

// arch-waiver public-header: forward delivery API. Content clients and origins
// use this complete cache policy contract at their shared boundary.

// Content this client has already fetched and verified, kept between runs.
//
// **This is what "local cache first" means**, and it is the difference between
// a game that starts instantly the second time and one that re-downloads its
// world every launch. The order in `DeliverySettings::Sources` decides which
// *origin* is tried first; this is consulted before any of them.
//
// **Addressed by asset root, and by nothing else.** A cache keyed on a name
// would go stale the moment content changed under that name, and would need an
// invalidation mechanism - which is precisely the subsystem the hash tree
// provides instead of having to be built. A content address cannot
// go stale: different content is a different key, so a new build populates new
// entries and the old ones age out.
//
// **Bytes are re-verified on read, and that is deliberate even though it costs
// a hash.** A cache lives in a directory a user, another program or a failing
// disk can write to, so trusting it is trusting the least protected thing in
// the delivery path. The alternative - verify on write only - means a single
// flipped bit becomes permanently cached corruption that reproduces on one
// machine and nowhere else, which is among the worst bugs to be handed. BLAKE3
// runs at gigabytes a second; the disk read this is paired with does not.
//
// **Every call takes the manifest's entry rather than a bare hash**, and that
// is not convenience. An asset root is a tree over chunk hashes, so verifying
// bytes against it needs the chunk list - `assets::VerifyAsset`. A cache that
// took a hash alone could only compare `Hasher::Of(bytes)` against the root,
// which is wrong for every asset cut into more than one chunk and right by
// coincidence for some that were not. Taking the entry makes the correct check
// the only one that can be written.
//
// @tier L11 · shared

#include <engine/assets/ContentHash.hpp>
#include <engine/assets/Manifest.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace engine::delivery {

	// The largest chunk read or written on its own. Four times what the chunker
	// cuts, so only a manifest built to waste memory is past it.
	//
	// @since v0.28
	inline constexpr uint32_t MAXIMUM_STREAMED_CHUNK_BYTES = 1024u * 1024u;

	// One cached asset, read a range at a time.
	//
	// What a video is played from: a few chunks are in memory and the file stays
	// on disk. Every chunk is checked against the manifest's hash when it is
	// read, because the directory can be written by anything, and one that fails
	// takes the entry with it so the next run fetches it again.
	//
	// @threadsafe
	// @since v0.28
	class CachedAsset {
	  public:
		// How many verified chunks are kept in memory for one asset.
		static constexpr size_t HELD_CHUNKS = 4;

		// The asset's length.
		uint64_t Bytes() const {
			return Described.TotalBytes;
		}

		// Copies `into.size()` bytes from `offset`.
		//
		// @return False when the range is past the end, the file is gone or a
		//         chunk under the range does not verify. `into` is then
		//         unspecified.
		bool Read(uint64_t offset, std::span<std::byte> into);

		// @private Opened by `ContentCache::OpenAsset`.
		CachedAsset(std::filesystem::path path, const assets::AssetEntry &asset);

		// @private Whether the file was there and had the asset's length.
		bool IsOpen() const {
			return Present;
		}

	  private:
		struct HeldChunk {
			size_t Index = 0;
			uint64_t UsedAt = 0;
			std::vector<std::byte> Bytes;
		};

		const HeldChunk *Load(size_t index);

		std::mutex Gate;
		std::filesystem::path Path;
		assets::AssetEntry Described;
		std::vector<uint64_t> Offsets;
		bool Present = false;

		// Opened by the first read, so an asset nobody plays holds no file handle.
		std::ifstream File;
		std::vector<HeldChunk> Held;
		uint64_t Reads = 0;
	};

	// An asset arriving into the cache in order, without being held in memory.
	//
	// Nothing is visible under the asset's address until `Commit`, and each
	// chunk is verified before it is written. Destroying an uncommitted one
	// removes what it wrote.
	//
	// @since v0.28
	class CacheWriter {
	  public:
		// @private Made by `ContentCache::Begin`.
		CacheWriter(std::filesystem::path path, const assets::AssetEntry &asset);
		~CacheWriter();
		CacheWriter(const CacheWriter &) = delete;
		CacheWriter &operator=(const CacheWriter &) = delete;

		// Takes the next bytes of the asset, in pieces of any size.
		//
		// @return False once a chunk does not verify, more arrives than the
		//         asset holds or the disk refuses. Stays false.
		bool Append(std::span<const std::byte> bytes);

		// Whether every chunk has arrived and verified.
		bool Complete() const {
			return !Failed && Next == Described.Chunks.size();
		}

	  private:
		friend class ContentCache;

		std::filesystem::path Path;
		std::filesystem::path Staging;
		assets::AssetEntry Described;
		std::ofstream File;
		std::vector<std::byte> Chunk;
		size_t Next = 0;
		bool Failed = false;
	};

	// A directory of verified content, addressed by asset root.
	//
	// **One owner, one thread.** A delivery client owns one and reads it from
	// the thread that pumps.
	//
	// @since v0.9
	class ContentCache {
	  public:
		// Opens or creates a cache directory.
		//
		// @param directory Where to keep content. Created if missing.
		// @param capacityBytes What it may hold before evicting.
		// @return The cache, or nothing when the directory could not be made -
		//         which is an ordinary outcome on a read-only install, and a
		//         client runs without a cache rather than refusing to start.
		static std::optional<ContentCache>
		Open(const std::filesystem::path &directory, uint64_t capacityBytes);

		// The directory in use.
		const std::filesystem::path &Directory() const {
			return Base;
		}

		// Reads an asset, verifying it against the manifest's description of it.
		//
		// A file that does not verify is **deleted** rather than returned or
		// left alone. Leaving it would make every later run pay the same failed
		// read; returning it would defeat the point of addressing content by
		// hash.
		//
		// @param asset The manifest's entry, which carries both the address to
		//        look under and the chunk list to check against.
		// @return The bytes, or nothing on a miss or a failed verification.
		std::optional<std::vector<std::byte>> Find(const assets::AssetEntry &asset);

		// Writes an asset, refusing bytes that are not what they claim to be.
		//
		// @param asset The manifest's entry.
		// @param bytes The content.
		// @return Whether it was stored. False for a verification failure -
		//         which is a caller bug rather than a cache failure, since
		//         everything reaching here should already have been verified
		//         against the manifest.
		bool Store(const assets::AssetEntry &asset, std::span<const std::byte> bytes);

		// Opens a cached asset to be read in ranges.
		//
		// @return Nothing when it is not cached or is cut into chunks past
		//         `MAXIMUM_STREAMED_CHUNK_BYTES`.
		// @since v0.28
		std::shared_ptr<CachedAsset> OpenAsset(const assets::AssetEntry &asset);

		// Starts writing an asset that arrives in order, making room for it.
		//
		// @return Null for an asset larger than the cache, one `OpenAsset` would
		//         refuse, or a disk that will not take it.
		// @since v0.28
		std::unique_ptr<CacheWriter> Begin(const assets::AssetEntry &asset);

		// Puts a finished asset under its address.
		//
		// @return Whether the cache now holds it.
		// @since v0.28
		bool Commit(std::unique_ptr<CacheWriter> writer);

		// Whether an asset is present, without reading or verifying it.
		//
		// For a diagnostic or a progress readout. Deciding whether to fetch
		// from this would be a check-then-act race with eviction - call `Find`.
		//
		// @param root The asset root.
		// @return Whether a file is there.
		bool Contains(const assets::ContentHash &root) const;

		// How many bytes are held.
		uint64_t Bytes() const;

		// How many assets are held.
		size_t Count() const;

		// The capacity in use.
		uint64_t Capacity() const {
			return Ceiling;
		}

		// Discards everything.
		void Clear();

	  private:
		explicit ContentCache(std::filesystem::path directory, uint64_t capacityBytes);

		// Where an asset's bytes live.
		//
		// Two hex characters of the hash as a subdirectory, then the full hash.
		// Not decoration: a hundred thousand files in one directory is slow to
		// enumerate on every filesystem and pathological on some, and the
		// fan-out costs one `mkdir`.
		std::filesystem::path PathOf(const assets::ContentHash &root) const;

		// Evicts least-recently-used entries until `incoming` would fit.
		void MakeRoom(uint64_t incoming);

		std::filesystem::path Base;
		uint64_t Ceiling = 0;

		// How many bytes this cache believes the directory holds.
		//
		// **A trigger, never an answer.** It decides whether `MakeRoom` walks
		// the directory at all; what gets evicted is always chosen from the
		// walk itself. Seeded by one scan when the cache is opened and kept up
		// by every store, eviction and clear, so in the ordinary case - this
		// process is the only writer - it is exact. When it is not, it is wrong
		// in a way that costs a scan or a small overshoot of the ceiling and
		// then corrects itself, because the scan replaces it with what was
		// found. An index that decided *which* entries exist could not make
		// that trade, which is why this holds a total and not a listing.
		uint64_t Held = 0;
	};
}

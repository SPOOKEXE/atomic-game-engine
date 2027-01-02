#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/delivery/GroupCodec.hpp>

#include <cstring>
#include <mutex>
#include <zdict.h>
#include <zstd.h>

namespace engine::delivery {

	// The dictionary digested once for decompression and once per compression
	// level, so a call references a table instead of rebuilding it.
	//
	// A compression table bakes its level in, which is why there is one per
	// level rather than one in all. Levels are created on first use under the
	// lock and never freed before the dictionary, so a returned pointer stays
	// valid for every copy that shares these tables.
	struct detail::DictionaryTables {
		std::mutex Lock;
		std::vector<std::pair<int, ZSTD_CDict *>> Compress;
		ZSTD_DDict *Decompress = nullptr;
		std::vector<std::byte> Raw;

		DictionaryTables() = default;
		DictionaryTables(const DictionaryTables &) = delete;
		DictionaryTables &operator=(const DictionaryTables &) = delete;
		~DictionaryTables() {
			for (const auto &[level, table] : Compress) {
				ZSTD_freeCDict(table);
			}
			ZSTD_freeDDict(Decompress);
		}

		// The compression table for `level`, or null when Zstd refused it.
		const ZSTD_CDict *ForLevel(int level) {
			const std::lock_guard<std::mutex> guard(Lock);
			for (const auto &[held, table] : Compress) {
				if (held == level) {
					return table;
				}
			}
			ZSTD_CDict *table = ZSTD_createCDict(Raw.data(), Raw.size(), level);
			if (table != nullptr) {
				Compress.emplace_back(level, table);
			}
			return table;
		}
	};

	namespace {
		using engine::assets::ContentHash;
		using engine::assets::Hasher;

		// A Zstd context, closed however the function leaves.
		//
		// The C API hands back raw pointers with paired free functions, and
		// every early return below is a leak without this. There are six such
		// returns, which is exactly the count at which remembering stops working.
		template <typename Context, void (*Free)(Context *)> class Owned {
		  public:
			explicit Owned(Context *context) : Held(context) {}
			~Owned() {
				if (Held != nullptr) {
					Free(Held);
				}
			}

			Owned(const Owned &) = delete;
			Owned &operator=(const Owned &) = delete;

			Context *Get() const {
				return Held;
			}
			explicit operator bool() const {
				return Held != nullptr;
			}

		  private:
			Context *Held;
		};

		void FreeCompress(ZSTD_CCtx *context) {
			ZSTD_freeCCtx(context);
		}
		void FreeDecompress(ZSTD_DCtx *context) {
			ZSTD_freeDCtx(context);
		}

		using CompressContext = Owned<ZSTD_CCtx, FreeCompress>;
		using DecompressContext = Owned<ZSTD_DCtx, FreeDecompress>;

		std::optional<std::vector<std::byte>>
		CompressWith(std::span<const std::byte> payload, const ZSTD_CDict *dictionary, int level) {
			CompressContext context(ZSTD_createCCtx());
			if (!context) {
				return std::nullopt;
			}

			// The advanced API rather than ZSTD_compressCCtx, for one parameter:
			// the content checksum.
			//
			// **Zstd leaves it off by default**, and with it off a frame with a
			// flipped byte decompresses cleanly to the right length and the
			// wrong content. The chunk hashes would still catch that downstream
			// - a client verifies everything against the signed manifest root -
			// but only after a whole group has been transferred and expanded,
			// and with nothing saying the transport was at fault rather than the
			// origin. Four bytes per frame buys the error where it happened.
			if (ZSTD_isError(ZSTD_CCtx_setParameter(context.Get(), ZSTD_c_compressionLevel, level)) ||
				ZSTD_isError(ZSTD_CCtx_setParameter(context.Get(), ZSTD_c_checksumFlag, 1))) {
				return std::nullopt;
			}

			if (dictionary != nullptr && ZSTD_isError(ZSTD_CCtx_refCDict(context.Get(), dictionary))) {
				return std::nullopt;
			}

			const size_t bound = ZSTD_compressBound(payload.size());
			std::vector<std::byte> frame(bound);

			const size_t written =
				ZSTD_compress2(context.Get(), frame.data(), frame.size(), payload.data(), payload.size());

			if (ZSTD_isError(written)) {
				engine::core::Metrics::Count("cdn.codec.compress.failed", 1.0);
				return std::nullopt;
			}

			frame.resize(written);
			engine::core::Metrics::Count("cdn.codec.compressed.in", static_cast<double>(payload.size()));
			engine::core::Metrics::Count("cdn.codec.compressed.out", static_cast<double>(written));
			return frame;
		}

		std::optional<std::vector<std::byte>> DecompressWith(
			std::span<const std::byte> frame, const ZSTD_DDict *dictionary, uint64_t expectedBytes
		) {
			const auto refuse = []() -> std::optional<std::vector<std::byte>> {
				engine::core::Metrics::Count("cdn.codec.decompress.refused", 1.0);
				return std::nullopt;
			};

			if (frame.empty() || expectedBytes == 0 || expectedBytes > GroupCodec::MAXIMUM_PAYLOAD_BYTES) {
				return refuse();
			}

			// The buffer is sized from `expectedBytes` and nothing else.
			//
			// ZSTD_getFrameContentSize would answer what the *frame* claims, and
			// a frame is attacker-controlled: a few kilobytes on the wire can
			// declare a multi-gigabyte payload, and sizing against that is the
			// classic decompression bomb. The manifest already records what this
			// bundle weighs and the manifest is signed, so that is the number
			// worth believing.
			//
			// The frame's own claim is still read first: every publisher writes
			// it, so one that disagrees with the manifest is refused before the
			// buffer exists rather than after it was filled.
			if (ZSTD_getFrameContentSize(frame.data(), frame.size()) != expectedBytes) {
				return refuse();
			}
			std::vector<std::byte> payload(static_cast<size_t>(expectedBytes));

			DecompressContext context(ZSTD_createDCtx());
			if (!context) {
				return refuse();
			}

			size_t written = 0;
			if (dictionary != nullptr) {
				written = ZSTD_decompress_usingDDict(
					context.Get(), payload.data(), payload.size(), frame.data(), frame.size(), dictionary
				);
			} else {
				written = ZSTD_decompressDCtx(
					context.Get(), payload.data(), payload.size(), frame.data(), frame.size()
				);
			}

			if (ZSTD_isError(written)) {
				return refuse();
			}

			// Exactly, not at most. A frame that decompresses short is content
			// that does not match what the manifest describes, and truncating or
			// padding to fit would hand the hash check something the origin
			// never sent.
			if (written != expectedBytes) {
				return refuse();
			}

			engine::core::Metrics::Count("cdn.codec.decompressed", 1.0);
			return payload;
		}
	}

	std::optional<Dictionary>
	Dictionary::Train(std::span<const std::span<const std::byte>> samples, size_t capacityBytes) {
		ENGINE_PROFILE_CAT("Dictionary::Train", core::ProfileCategory::Assets);

		if (samples.empty() || capacityBytes == 0) {
			return std::nullopt;
		}

		// ZDICT wants the samples end to end in one buffer plus their lengths,
		// so they are flattened here rather than the caller being asked to
		// present them that way - a caller holding a vector of files should not
		// have to know the trainer's calling convention.
		std::vector<std::byte> flattened;
		std::vector<size_t> sizes;
		sizes.reserve(samples.size());
		for (const std::span<const std::byte> &sample : samples) {
			if (sample.empty()) {
				continue;
			}
			flattened.insert(flattened.end(), sample.begin(), sample.end());
			sizes.push_back(sample.size());
		}

		if (sizes.empty()) {
			return std::nullopt;
		}

		std::vector<std::byte> trained(capacityBytes);
		const size_t written = ZDICT_trainFromBuffer(
			trained.data(),
			trained.size(),
			flattened.data(),
			sizes.data(),
			static_cast<unsigned>(sizes.size())
		);

		if (ZDICT_isError(written)) {
			// Passed through rather than papered over. A dictionary trained on
			// too little is worse than none: it ships to every client and costs
			// bytes on every fetch while buying nothing.
			engine::core::Metrics::Count("cdn.codec.train.failed", 1.0);
			return std::nullopt;
		}

		trained.resize(written);
		return Load(trained);
	}

	std::optional<Dictionary> Dictionary::Load(std::span<const std::byte> bytes) {
		if (bytes.empty()) {
			return std::nullopt;
		}

		// Zstd will happily use arbitrary bytes as a "raw content" dictionary,
		// which is legal and useless. Refusing anything without the trained
		// dictionary's magic keeps a misconfiguration - a manifest shipped where
		// a dictionary was expected - from silently costing ratio on every group
		// for the life of a deployment.
		if (ZDICT_getDictID(bytes.data(), bytes.size()) == 0) {
			return std::nullopt;
		}

		auto tables = std::make_shared<detail::DictionaryTables>();
		tables->Raw.assign(bytes.begin(), bytes.end());
		tables->Decompress = ZSTD_createDDict(tables->Raw.data(), tables->Raw.size());
		if (tables->Decompress == nullptr) {
			return std::nullopt;
		}

		Dictionary dictionary;
		dictionary.Address = Hasher::Of(bytes);
		dictionary.Prepared = std::move(tables);
		return dictionary;
	}

	std::span<const std::byte> Dictionary::Bytes() const {
		return Prepared->Raw;
	}

	std::optional<std::vector<std::byte>>
	GroupCodec::Compress(std::span<const std::byte> payload, int level) {
		ENGINE_PROFILE_CAT("GroupCodec::Compress", core::ProfileCategory::Assets);
		return CompressWith(payload, nullptr, level);
	}

	std::optional<std::vector<std::byte>>
	GroupCodec::Compress(std::span<const std::byte> payload, const Dictionary &dictionary, int level) {
		ENGINE_PROFILE_CAT("GroupCodec::Compress", core::ProfileCategory::Assets);
		const ZSTD_CDict *table = dictionary.Prepared->ForLevel(level);
		if (table == nullptr) {
			return std::nullopt;
		}
		return CompressWith(payload, table, level);
	}

	std::optional<std::vector<std::byte>>
	GroupCodec::Decompress(std::span<const std::byte> frame, uint64_t expectedBytes) {
		ENGINE_PROFILE_CAT("GroupCodec::Decompress", core::ProfileCategory::Assets);
		return DecompressWith(frame, nullptr, expectedBytes);
	}

	std::optional<std::vector<std::byte>> GroupCodec::Decompress(
		std::span<const std::byte> frame, const Dictionary &dictionary, uint64_t expectedBytes
	) {
		ENGINE_PROFILE_CAT("GroupCodec::Decompress", core::ProfileCategory::Assets);
		return DecompressWith(frame, dictionary.Prepared->Decompress, expectedBytes);
	}

	struct GroupExpander::State {
		DecompressContext Context{ZSTD_createDCtx()};
		// Keeps the tables alive for as long as the context refers to them.
		std::optional<Dictionary> Codebook;
		Sink Into;
		std::vector<std::byte> Room = std::vector<std::byte>(ZSTD_DStreamOutSize());
		uint64_t Remaining = 0;
		bool Ended = false;
		bool Failed = false;
	};

	GroupExpander::GroupExpander(const Dictionary *dictionary, uint64_t expectedBytes, Sink sink)
		: Data(std::make_unique<State>()) {
		// The most history a frame may ask this end to keep, 32 MiB. Every
		// level below the "ultra" ones asks for 8 MiB or less, and the library's
		// own limit of 128 MiB is the frame's to claim.
		constexpr int MAXIMUM_WINDOW_LOG = 25;

		State &state = *Data;
		state.Into = std::move(sink);
		state.Remaining = expectedBytes;
		if (dictionary != nullptr) {
			state.Codebook = *dictionary;
		}
		state.Failed =
			!state.Context || expectedBytes == 0 || expectedBytes > GroupCodec::MAXIMUM_PAYLOAD_BYTES ||
			ZSTD_isError(
				ZSTD_DCtx_setParameter(state.Context.Get(), ZSTD_d_windowLogMax, MAXIMUM_WINDOW_LOG)
			) ||
			(dictionary != nullptr &&
			 ZSTD_isError(ZSTD_DCtx_refDDict(state.Context.Get(), dictionary->Prepared->Decompress)));
	}

	GroupExpander::~GroupExpander() = default;

	bool GroupExpander::Append(std::span<const std::byte> frame) {
		ENGINE_PROFILE_CAT("GroupExpander::Append", core::ProfileCategory::Assets);
		State &state = *Data;
		ZSTD_inBuffer in{frame.data(), frame.size(), 0};
		bool draining = false;
		while (!state.Failed && (in.pos < in.size || draining)) {
			if (state.Ended) {
				// Bytes after the frame are nothing a publisher writes.
				state.Failed = in.pos < in.size;
				break;
			}
			ZSTD_outBuffer out{state.Room.data(), state.Room.size(), 0};
			const size_t left = ZSTD_decompressStream(state.Context.Get(), &out, &in);
			if (ZSTD_isError(left) || out.pos > state.Remaining) {
				state.Failed = true;
				break;
			}
			state.Remaining -= out.pos;
			state.Ended = left == 0;
			draining = out.pos == out.size;
			if (out.pos != 0 && !state.Into(std::span<const std::byte>(state.Room.data(), out.pos))) {
				state.Failed = true;
			}
		}
		if (state.Failed) {
			core::Metrics::Count("cdn.codec.decompress.refused", 1.0);
		}
		return !state.Failed;
	}

	bool GroupExpander::Finished() const {
		return !Data->Failed && Data->Ended && Data->Remaining == 0;
	}
}

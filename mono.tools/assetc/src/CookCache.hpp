#pragma once

// Finished cooks, found again by what went into them.
//
// Two steps, because what a source reads is only known after it is cooked. The
// action key is everything known before: cooker, settings, name, role and the
// source's own bytes. It leads to the list of files that cook read. Those files
// as they are now complete the result key, which leads to the rows and notes.
// Payloads sit in a `ChunkStore` by their own hash.
//
// Every record starts with its checksum and every payload is checked against
// its name, so a damaged or half-written cache is a miss and never wrong bytes.

#include "SourceReads.hpp"

#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/ContentHash.hpp>

#include <assetc/Bake.hpp>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace assetc {

	// What one source gave.
	struct CookResult {
		// `Baked::Payload` is empty in a result the cache answered, until
		// `CookCache::Payload` is asked for the hash beside it.
		std::vector<Baked> Rows;
		std::vector<engine::assets::ContentHash> Payloads;
		std::vector<Note> Notes;
		uint64_t SourceBytes = 0;
		size_t DanglingTextures = 0;
		size_t Failures = 0;
		size_t Refused = 0;
	};

	// What earlier runs wrote into one output directory, by asset name.
	struct WrittenOutput {
		engine::assets::ContentHash Hash;
		// Every source that gives it. Two models may share a linear copy of one
		// normal map.
		std::set<std::string> Sources;
	};
	using OutputLedger = std::map<std::string, WrittenOutput>;

	class CookCache {
	  public:
		// What a dependency is worth now. The same for the whole run.
		using StateOf = std::function<engine::assets::ContentHash(const Dependency &)>;

		// Nothing when the directory cannot be made or read.
		static std::optional<CookCache> Open(const std::filesystem::path &directory);

		std::optional<CookResult> Find(const engine::assets::ContentHash &action, const StateOf &state) const;

		// Keeps a cook with what it read. Only a result without a failure is
		// worth keeping. False when the disk refused it, which only costs time.
		bool Store(
			const engine::assets::ContentHash &action,
			const std::map<Dependency, engine::assets::ContentHash> &reads,
			const CookResult &result
		);

		// A row's bytes, checked against their hash.
		std::optional<std::vector<std::byte>> Payload(const engine::assets::ContentHash &hash) const {
			return Chunks.Read(hash);
		}

		// Forgets a payload that `Payload` refused, so the next cook writes it.
		void Drop(const engine::assets::ContentHash &hash) {
			(void)Chunks.Remove(hash);
		}

		// The ledger of one output directory. Empty when there is none or it is
		// damaged, which leaves old files where they are.
		OutputLedger ReadOutputs(const std::filesystem::path &output) const;
		bool WriteOutputs(const std::filesystem::path &output, const OutputLedger &ledger) const;

	  private:
		CookCache(std::filesystem::path records, engine::assets::ChunkStore chunks)
			: Records(std::move(records)), Chunks(std::move(chunks)) {}

		std::filesystem::path PathOf(const engine::assets::ContentHash &key) const;
		std::optional<std::vector<std::byte>> ReadRecord(const engine::assets::ContentHash &key) const;
		bool WriteRecord(const engine::assets::ContentHash &key, std::span<const std::byte> body) const;

		std::filesystem::path Records;
		engine::assets::ChunkStore Chunks;
	};
}

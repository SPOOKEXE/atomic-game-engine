#pragma once

// The files one cook read, so a later run knows what can change its result.
//
// Every read in this tool goes through `ReadSource` or tells `SourceReads::Note`.
// A scope collects them on its own thread: a cook is synchronous, so the thread
// sees exactly one open scope.

#include <engine/assets/ContentHash.hpp>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace assetc {

	// One thing outside a source that decided what it became.
	struct Dependency {
		enum class Way : uint8_t {
			// The bytes of a file relative to the input.
			Bytes,
			// Only whether that file is there.
			Presence,
			// A question the caller answered, such as where a store put a file.
			Answer,
		};

		Way Kind = Way::Bytes;
		std::string Name;

		auto operator<=>(const Dependency &) const = default;
	};

	// Collects what is read between its construction and its end, with what it
	// was worth at that moment. A file that changes while it is cooked therefore
	// never vouches for the older result.
	//
	// Scopes do not nest: the inner one would hide reads from the outer.
	class SourceReads {
	  public:
		explicit SourceReads(const std::filesystem::path &input);
		~SourceReads();
		SourceReads(const SourceReads &) = delete;
		SourceReads &operator=(const SourceReads &) = delete;

		// Sorted, so the record of a cook does not depend on the order of reads.
		// A file that was looked for and is missing has the zero hash: its
		// arrival changes the result.
		const std::map<Dependency, engine::assets::ContentHash> &Found() const {
			return Held;
		}

		// Nothing without an open scope on this thread.
		static void Note(
			const std::filesystem::path &path, Dependency::Way way, const engine::assets::ContentHash &state
		);
		static void NoteAnswer(std::string question, std::string_view answer);

	  private:
		std::filesystem::path Input;
		std::filesystem::path CanonicalInput;
		std::map<Dependency, engine::assets::ContentHash> Held;
	};

	// The state of a file that is there and was only looked for.
	engine::assets::ContentHash PresentState();

	// The state of bytes that were read. Zero for none.
	engine::assets::ContentHash BytesState(std::span<const std::byte> bytes);

	// The state of an answer. A question nobody answers has the empty text.
	engine::assets::ContentHash AnswerState(std::string_view answer);

	// The whole file, noted, or nothing when it is missing or empty.
	std::vector<std::byte> ReadSource(const std::filesystem::path &path);

	// Whether the file is there, noted either way.
	bool SourceExists(const std::filesystem::path &path);
}

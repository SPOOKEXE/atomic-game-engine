#include "SourceReads.hpp"

#include <fstream>
#include <utility>

namespace assetc {

	using engine::assets::ContentHash;
	using engine::assets::Hasher;

	namespace {
		thread_local SourceReads *OpenReads = nullptr;

		bool Inside(const std::filesystem::path &relative) {
			return !relative.empty() && relative != "." && *relative.begin() != "..";
		}

		ContentHash OfText(std::string_view text) {
			return Hasher::Of(std::as_bytes(std::span(text.data(), text.size())));
		}
	}

	SourceReads::SourceReads(const std::filesystem::path &input) : Input(input.lexically_normal()) {
		std::error_code error;
		CanonicalInput = std::filesystem::weakly_canonical(input, error);
		OpenReads = this;
	}

	SourceReads::~SourceReads() {
		OpenReads = nullptr;
	}

	void SourceReads::Note(const std::filesystem::path &path, Dependency::Way way, const ContentHash &state) {
		if (OpenReads == nullptr) return;
		// The walk joins names onto the input as it was given, and the image
		// graph reader works on canonical paths, so both roots are tried.
		std::filesystem::path relative = path.lexically_normal().lexically_relative(OpenReads->Input);
		if (!Inside(relative)) relative = path.lexically_relative(OpenReads->CanonicalInput);
		if (!Inside(relative)) return;
		OpenReads->Held.insert_or_assign(Dependency{way, relative.generic_string()}, state);
	}

	void SourceReads::NoteAnswer(std::string question, std::string_view answer) {
		if (OpenReads == nullptr) return;
		OpenReads->Held.insert_or_assign(
			Dependency{Dependency::Way::Answer, std::move(question)}, AnswerState(answer)
		);
	}

	ContentHash PresentState() {
		return OfText("present");
	}

	ContentHash AnswerState(std::string_view answer) {
		return OfText(answer);
	}

	ContentHash BytesState(std::span<const std::byte> bytes) {
		return bytes.empty() ? ContentHash{} : Hasher::Of(bytes);
	}

	std::vector<std::byte> ReadSource(const std::filesystem::path &path) {
		std::vector<std::byte> bytes;
		if (std::ifstream file(path, std::ios::binary | std::ios::ate); file) {
			if (const std::streamoff length = file.tellg(); length > 0) {
				bytes.resize(static_cast<size_t>(length));
				file.seekg(0, std::ios::beg);
				file.read(reinterpret_cast<char *>(bytes.data()), length);
				bytes.resize(static_cast<size_t>(file.gcount()));
			}
		}
		SourceReads::Note(path, Dependency::Way::Bytes, BytesState(bytes));
		return bytes;
	}

	bool SourceExists(const std::filesystem::path &path) {
		std::error_code error;
		const bool there = std::filesystem::is_regular_file(path, error);
		SourceReads::Note(path, Dependency::Way::Presence, there ? PresentState() : ContentHash{});
		return there;
	}
}

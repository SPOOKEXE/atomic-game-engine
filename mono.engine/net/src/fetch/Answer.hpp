#pragma once

// Reads one HTTP answer as it arrives, and no socket in the file.
//
// @tier L11 · shared

#include <engine/net/fetch/Client.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace engine::net::fetch {

	// Whether a field may be sent. A line break or a zero in one is a second
	// field, or a second request.
	//@{
	bool IsFieldName(std::string_view name);
	bool IsFieldValue(std::string_view value);
	//@}

	// The strict reader for an answer to one request.
	//
	// **Every way to say where the body ends is checked against the others.** Two
	// lengths, a length and chunks, or a folded field are all refused: a proxy in
	// between may have read them the other way, and then the rest of the bytes
	// are somebody's choice.
	class AnswerReader {
	  public:
		enum class State : uint8_t { NeedMore, Done, Failed };

		// @param isHead Whether the request was a `HEAD`, whose answer has a
		//               length and no body.
		AnswerReader(const AnswerLimits &limits, bool isHead) : Limits(limits), IsHead(isHead) {}

		// Takes the next bytes. What follows a whole answer is ignored.
		State Read(std::span<const std::byte> bytes);

		// Takes the end of the connection.
		//
		// @param isWhole Whether the peer proved that it had sent everything,
		//                which only TLS can do. A body that ends with the
		//                connection is accepted on that proof and no other.
		State End(bool isWhole);

		// How much body has been kept so far.
		size_t BodyBytes() const {
			return Got.Body.size();
		}

		// The answer, once `Done`.
		Answer Take() {
			return std::move(Got);
		}

		// Why it `Failed`.
		const std::string &Error() const {
			return Failure;
		}

	  private:
		enum class Stage : uint8_t {
			Status,
			Fields,
			Sized,
			UntilClose,
			ChunkSize,
			ChunkBody,
			ChunkEnd,
			Trailer,
			Done,
			Failed,
		};

		// Takes one line without its CR LF, or returns false when it is not all
		// here yet or the reader failed.
		bool TakeLine(std::span<const std::byte> &bytes);
		void ReadStatus();
		void ReadField(bool isTrailer);
		void ReadChunkSize();
		void HeadDone();
		void Keep(std::span<const std::byte> &bytes);
		void Fail(std::string why);

		const AnswerLimits Limits;
		const bool IsHead;
		Stage At = Stage::Status;
		std::string Line;
		size_t HeaderBytes = 0;
		size_t HeaderCount = 0;
		size_t Interim = 0;
		// What is left of the sized body or of the chunk.
		uint64_t Left = 0;
		// Bytes that only framed chunks.
		size_t Framing = 0;
		bool IsOldVersion = false;
		Answer Got;
		std::string Failure;
	};
}

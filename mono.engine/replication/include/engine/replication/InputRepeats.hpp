#pragma once

// @tier L12 · shared

#include <engine/core/Bytes.hpp>
#include <engine/replication/Protocol.hpp>

#include <cstdint>

namespace engine::replication {

	// The sending half of `InputsAgain`: numbers a connection's inputs and keeps
	// the last few that the server has not said it consumed.
	//
	// For each input: set `Input::Sequence` to `Next`, send it, and when the link
	// took it call `Took`. Then send what `Write` wrote.
	//
	// @since v0.28
	class InputRepeats {
	  public:
		// The number the next input gets.
		uint64_t Next() const {
			return Newest + 1;
		}

		// Counts an input the link took.
		//
		// Starts the run over after one that cannot be repeated, because it is too
		// large or its tick does not follow the last one's.
		void Took(const Input &input);

		// Writes the run as an `InputsAgain`.
		//
		// @param consumed The tick the server has consumed inputs through.
		// @return `false`, with nothing written, when all it has is the input that
		//         was just sent.
		bool Write(core::ByteWriter &writer, uint64_t consumed);

	  private:
		uint64_t Newest = 0;
		InputsAgain Run;
	};
}

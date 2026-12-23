#include <engine/replication/InputRepeats.hpp>

#include <algorithm>
#include <cstddef>
#include <limits>

namespace engine::replication {

	void InputRepeats::Took(const Input &input) {
		Newest++;
		if (!Run.Inputs.empty()) {
			const uint64_t last = Run.Inputs.back().Tick;
			if (input.Tick < last || input.Tick - last > std::numeric_limits<uint16_t>::max())
				Run.Inputs.clear();
		}
		if (input.Bytes.size() > MAXIMUM_REPEATED_INPUT_BYTES) {
			Run.Inputs.clear();
			return;
		}
		if (Run.Inputs.size() == MAXIMUM_REPEATED_INPUTS) Run.Inputs.erase(Run.Inputs.begin());
		Run.Inputs.push_back(input);
	}

	bool InputRepeats::Write(core::ByteWriter &writer, uint64_t consumed) {
		const auto kept = std::ranges::find_if(Run.Inputs, [consumed](const Input &input) {
			return input.Tick > consumed;
		});
		Run.Inputs.erase(Run.Inputs.begin(), kept);
		if (Run.Inputs.size() < 2) return false;
		Run.First = Newest - Run.Inputs.size() + 1;
		WriteMessage(writer, Run);
		return true;
	}
}

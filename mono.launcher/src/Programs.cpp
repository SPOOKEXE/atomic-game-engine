#include <launcher/Programs.hpp>
#include <system_error>

namespace launcher {

	bool ProgramPresent(const std::filesystem::path &program) {
		// The non-throwing overload: a path on a volume that has gone away
		// throws from the other one, and a launcher that aborts because a
		// network drive is slow is worse than one that greys out a button.
		std::error_code failure;
		return std::filesystem::is_regular_file(program, failure);
	}
}

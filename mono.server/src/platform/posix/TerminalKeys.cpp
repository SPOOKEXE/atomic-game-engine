#include "../../ProfilerKeys.hpp"

#include <array>
#include <termios.h>
#include <unistd.h>

namespace server {
	namespace {
		// Whether this process may use the terminal. Touching it from the
		// background stops the process.
		bool InForeground() {
			return ::tcgetpgrp(STDIN_FILENO) == ::getpgrp();
		}

		class PosixTerminalKeys final : public TerminalKeys {
		  public:
			explicit PosixTerminalKeys(const termios &original) : Original(original) {}

			~PosixTerminalKeys() override {
				if (InForeground()) ::tcsetattr(STDIN_FILENO, TCSANOW, &Original);
			}

			std::string Read() override {
				if (!InForeground()) return {};
				std::array<char, 64> buffer{};
				const ssize_t taken = ::read(STDIN_FILENO, buffer.data(), buffer.size());
				return taken > 0 ? std::string(buffer.data(), static_cast<size_t>(taken)) : std::string();
			}

		  private:
			termios Original;
		};
	}

	std::unique_ptr<TerminalKeys> TerminalKeys::Open() {
		if (::isatty(STDIN_FILENO) != 1 || ::isatty(STDOUT_FILENO) != 1 || !InForeground()) return nullptr;
		termios original{};
		if (::tcgetattr(STDIN_FILENO, &original) != 0) return nullptr;
		termios keys = original;
		// `ISIG` and output processing stay on, so Ctrl-C and the log are as before.
		keys.c_lflag &= static_cast<tcflag_t>(~(ECHO | ICANON));
		// A read with nothing waiting returns nothing.
		keys.c_cc[VMIN] = 0;
		keys.c_cc[VTIME] = 0;
		if (::tcsetattr(STDIN_FILENO, TCSANOW, &keys) != 0) return nullptr;
		return std::make_unique<PosixTerminalKeys>(original);
	}
}

#include "../../ProfilerKeys.hpp"

#include <windows.h>

namespace server {
	namespace {
		class WindowsTerminalKeys final : public TerminalKeys {
		  public:
			WindowsTerminalKeys(HANDLE input, DWORD original) : Input(input), Original(original) {}

			~WindowsTerminalKeys() override {
				::SetConsoleMode(Input, Original);
			}

			// Events and not bytes: a console also queues key releases, focus and
			// resizes, and reading its bytes would wait past those for a key.
			std::string Read() override {
				std::string typed;
				DWORD waiting = 0;
				while (::GetNumberOfConsoleInputEvents(Input, &waiting) && waiting > 0) {
					INPUT_RECORD record{};
					DWORD taken = 0;
					if (!::ReadConsoleInputW(Input, &record, 1, &taken) || taken == 0) break;
					if (record.EventType != KEY_EVENT || !record.Event.KeyEvent.bKeyDown) continue;
					const KEY_EVENT_RECORD &key = record.Event.KeyEvent;
					if (key.wVirtualKeyCode == VK_F1)
						typed += "\x1bOP";
					else if (key.uChar.UnicodeChar > 0 && key.uChar.UnicodeChar < 0x80 &&
							 key.uChar.UnicodeChar != 0x1b)
						typed += static_cast<char>(key.uChar.UnicodeChar);
				}
				return typed;
			}

		  private:
			HANDLE Input;
			DWORD Original;
		};
	}

	std::unique_ptr<TerminalKeys> TerminalKeys::Open() {
		const HANDLE input = ::GetStdHandle(STD_INPUT_HANDLE);
		const HANDLE output = ::GetStdHandle(STD_OUTPUT_HANDLE);
		DWORD original = 0;
		DWORD ignored = 0;
		// Both fail for a handle that is not a console.
		if (!::GetConsoleMode(input, &original) || !::GetConsoleMode(output, &ignored)) return nullptr;
		// `ENABLE_PROCESSED_INPUT` stays as it was, so Ctrl-C is still a signal.
		const DWORD keys = original & ~static_cast<DWORD>(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT);
		if (!::SetConsoleMode(input, keys)) return nullptr;
		return std::make_unique<WindowsTerminalKeys>(input, original);
	}
}

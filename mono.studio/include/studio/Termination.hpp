#pragma once

// SIGINT and SIGTERM, told apart from closing the window.
//
// SDL turns both signals into the same `SDL_EVENT_QUIT` that closing the last
// window sends, and the editor answers that event with the unsaved-changes
// prompt. A signal comes from a terminal or a process manager with nobody at
// the window to answer it, so Studio catches the two signals itself and
// `Editor::PumpEvents` stops without asking. Studio has no autosave, so the
// log says when unsaved work is discarded.
//
// @tier L13 · client

namespace studio {

	// Catches SIGINT and SIGTERM for the rest of the process.
	//
	// Call before `SDL_Init`: SDL installs its own handlers only where a signal
	// still has the default one, so it leaves these in place.
	//
	// @since v0.26
	void InstallTerminationHandlers();

	// The signal caught since the last `TakeTerminationSignal`, or 0.
	//
	// @return The signal number, without clearing it.
	// @since v0.26
	int PendingTerminationSignal();

	// The signal caught since the last call, or 0, and clears it.
	//
	// @return The signal number.
	// @since v0.26
	int TakeTerminationSignal();

	// "SIGINT", "SIGTERM" or "signal", for a log line.
	//
	// @param signal A signal number.
	// @return A name with static storage.
	// @since v0.26
	const char *TerminationSignalName(int signal);
}

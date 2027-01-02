#pragma once

// The operating system window, the GPU device and the Dear ImGui context.
//
// Dear ImGui builds lists of triangles and nothing else: something has to open
// a window, deliver input and draw the lists. Here that is SDL and Dear ImGui's
// own SDL GPU backend, not `Engine::render`, so the program needs no shader,
// font or library file beside it.
//
// Headless opens no window and no device. The panels still run, which is what
// `--headless --frames N` checks on a machine with no display.
//
// @tier L13 · client
// @since v0.29

#include <string>

struct SDL_GPUDevice;
struct SDL_Window;

namespace installer {

	// One window with an interface in it.
	class Window {
	  public:
		Window() = default;
		~Window();

		Window(const Window &) = delete;
		Window &operator=(const Window &) = delete;

		// Opens the window and creates the interface context.
		//
		// @param title    The title bar text.
		// @param width    Width in window units.
		// @param height   Height in window units.
		// @param scale    Multiplied into the text size and the spacing.
		// @param headless Create the interface and nothing to draw it on.
		// @param error    Why it failed.
		// @return False when no window or no usable GPU device could be opened.
		bool Open(const std::string &title, int width, int height, float scale, bool headless,
				  std::string &error);

		// Waits briefly for input, passes it to the interface and starts a
		// frame. An idle window wakes four times a second, so progress text
		// keeps moving and a form nobody touches costs almost nothing.
		//
		// @param frameSeconds Time since the last frame, used when headless.
		// @return False once the user asked to close the window.
		bool Begin(float frameSeconds);

		// Finishes the frame `Begin` started and draws it.
		void End();

	  private:
		SDL_Window *Handle = nullptr;
		SDL_GPUDevice *Device = nullptr;
		// Frames left to draw promptly after the last input.
		int Settling = 0;
		bool Context = false;
		bool Claimed = false;
		bool Backends = false;
	};

	// Tells the user why the program cannot start, in a message box. A program
	// started from a file manager has no console to read an error in.
	void ShowStartupError(const std::string &message);
}

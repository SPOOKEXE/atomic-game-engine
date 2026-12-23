#pragma once

// What the person at the machine sees and decides about input a script makes.
//
// `AutomationService` scripts play the game through the client's own input path.
// The client says so on the screen for as long as they do, and one key stops them
// until it is pressed again.
//
// @tier client

#include <string>
#include <string_view>

namespace client {

	// The line over the picture, and the permission behind it.
	//
	// @since v0.28
	// @client
	class ScriptInputNotice {
	  public:
		// Whether scripts may drive the input at all.
		bool Allowed = true;

		// What the player presses to stop or allow it, as the line spells it.
		std::string Key = "F11";

		// Gives or takes the permission, and says so for a while.
		void Toggle(double now);

		// Takes one frame.
		//
		// @param driving Whether a script holds or queued anything.
		// @param now     The host's clock, in seconds.
		void Update(bool driving, double now);

		// The line to draw, or empty.
		std::string_view Text() const {
			return Line;
		}

	  private:
		std::string Line;
		double DrivenUntil = 0.0;
		double SaidUntil = 0.0;
	};
}

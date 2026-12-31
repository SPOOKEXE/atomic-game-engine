#pragma once

// The settings that this module owns: what a web page tells its client of the server it joins.
//
// @tier L11 · shared
// @since v0.28

namespace engine::net {

	// Declares the settings. Called by a program that a page can be, before it applies its own.
	// Outside a page there are none.
	//
	// @return `false` when a name collided, which is a bug in a table.
	bool DeclareFlags();
}

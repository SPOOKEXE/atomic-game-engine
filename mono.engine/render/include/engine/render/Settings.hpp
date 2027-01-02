#pragma once

// The settings under `render` that this module owns.
//
// Switches for whoever works on the renderer: how fast a run without a window may
// draw, which device features it uses, and where it writes its probes. What a
// player or a game chooses is in the client's settings and in the render pipeline.
//
// @tier L12 · client
// @since v0.28

namespace engine::render {

	// Declares the settings. Called by a program that draws, before it applies its
	// own. The renderer reads them where it is built, and nothing applies them.
	//
	// @return `false` when a name collided, which is a bug in a table.
	bool DeclareFlags();
}

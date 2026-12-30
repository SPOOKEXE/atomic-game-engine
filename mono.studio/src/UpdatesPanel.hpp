#pragma once

// The Updates panel: what was updated in each frame, by the place that did it, from
// `core::DeltaProfile`. The frame graph beside it says how long work took. This says
// that it ran, how much it looked at and how much of that was new.
//
// `UpdatesModel` works out everything shown. This draws it.
//
// @tier L13 · client

#include "UpdatesModel.hpp"

#include <string>

namespace studio {

	struct UpdatesPanel {
		bool Show = false;
		// Whether the body was drawn in the last frame: open, and no hidden dock tab.
		// Counting follows this, so a panel behind another tab costs nothing.
		bool Visible = false;
		// Whether a control tool or anything else beside the panel wants the counts. It
		// stands until that asker clears it.
		bool WantedByControl = false;
		// Whether a frame graph is seen, whose saved report has a section of the counts.
		bool WantedByGraph = false;
		// Whether counting was switched on by Studio, which then may switch it off.
		bool Counting = false;

		UpdatesModel Model;

		// The marked place is to be scrolled to.
		bool Follow = false;
		// The outcome of the last copy or save, shown until `NoteUntil` (imgui time).
		//@{
		std::string Note;
		double NoteUntil = -1.0;
		//@}
	};

	// Draws the body into the current window.
	void DrawUpdatesPanel(UpdatesPanel &panel);

	// Counts from now on, for a reader beside the panel, until `WantedByControl` is
	// cleared. The control tool `update_counts` collects with this.
	void KeepCountingUpdates(UpdatesPanel &panel);

	// Counts while the panel, a frame graph or a control tool wants it, and closes the frame. Call it
	// once for each frame of Studio. Counting that somebody else switched on stays on.
	void CountUpdates(UpdatesPanel &panel);
}

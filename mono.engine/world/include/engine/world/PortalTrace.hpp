#pragma once

// Log traces for one crossing of a wormhole between worlds.
//
// A crossing runs through five modules in up to three programs, so its traces
// share one table here, the lowest module they all see. Each is a flag,
// `portal.trace.<name>`, off unless somebody asks:
//
//     client --flag portal.trace.eye-source
//     ATOMIC_PORTAL_TRACE_TRANSFER=1 just test engine.script.wormholetransfer
//
// Every trace but `transfer` stops by itself after a fixed count of lines, so
// one that is left on does not fill a log.
//
// @tier L4 · shared
// @since v0.28

#include <cstdint>

namespace engine::world {
	struct PresentationMessage;

	// One part of a crossing that can be traced.
	enum class PortalTrace : uint8_t {
		// The client asks for a picture of the far world: `portal.trace.eye-submit`.
		EyeSubmit,

		// The far world takes the request, draws and answers: `portal.trace.eye-producer`.
		EyeProducer,

		// The client takes the picture in, keeps it and drops it: `portal.trace.eye-source`.
		EyeSource,

		// A picture waits in a server's outgoing stream: `portal.trace.presentation-queue`.
		PresentationQueue,

		// A body is handed from one world's authority to the next: `portal.trace.transfer`.
		Transfer,

		// The client takes over its own body in the far world: `portal.trace.native-motion`.
		NativeMotion,

		Count,
	};

	// Declares the flags under `portal.trace`.
	//
	// Called by a program before it applies its settings.
	//
	// @return `false` when a name collided, which is a bug in a table.
	bool DeclarePortalTraceFlags();

	// Whether somebody asked for `trace`.
	//
	// The settings are read at the first call and kept, so ask as often as you
	// like, and only after a program applied its settings.
	//
	// @param trace The part of the crossing.
	// @return `true` when its lines are to be logged.
	bool Traced(PortalTrace trace);

	// Whether `message` answers the first picture one view of a mouth asked for.
	//
	// The presentation queue trace follows only that one from the server's
	// inbox to the network, which is what keeps it short.
	//
	// @param message A message on its way to a client.
	// @return `true` for the first reply of a view, whatever its world is called.
	bool FirstPortalReply(const PresentationMessage &message);
}

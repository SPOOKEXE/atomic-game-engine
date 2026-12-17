// Reads the call frames of a running QuickJS context, for `debug.traceback` and
// `debug.addlabel`. The public interface only offers the finished text of
// `Error.stack`, cut at 64 frames, and cannot tell two calls apart.
#pragma once

#include <quickjs.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// A frame that is running or, for an async function, waiting. Valid until the
// native function that asked returns.
typedef struct MonoJsFrame MonoJsFrame;

// What one frame is. `Name` and `File` are freed with `JS_FreeCString` and may
// be null.
typedef struct MonoJsFrameInfo {
	const char *Name;
	const char *File;
	int Line;
	int Column;
} MonoJsFrameInfo;

// The running native function's own frame, or null.
MonoJsFrame *mono_js_frame(JSContext *context);

// The frame that called `frame`, or null at the outermost.
MonoJsFrame *mono_js_caller(MonoJsFrame *frame);

// Whether the frame runs a script's function and not a native one.
bool mono_js_frame_is_script(const MonoJsFrame *frame);

MonoJsFrameInfo mono_js_frame_info(JSContext *context, const MonoJsFrame *frame);

// A number the frame carries until its call ends. Always zero on a 32-bit
// build, where a value has no room for one.
uint32_t mono_js_frame_mark(const MonoJsFrame *frame);
void mono_js_set_frame_mark(MonoJsFrame *frame, uint32_t mark);

#ifdef __cplusplus
}
#endif

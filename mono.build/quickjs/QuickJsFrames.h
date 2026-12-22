// What the engine needs of QuickJS and its public interface does not offer.
//
// The call frames of a running context, for `debug.traceback` and
// `debug.addlabel`: the public interface only has the finished text of
// `Error.stack`, cut at 64 frames, and cannot tell two calls apart. And the two
// counts a script's budget is made of, safepoints and large allocations.
#pragma once

#include <quickjs.h>
#include <stdbool.h>
#include <stddef.h>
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

// How many safepoints pass between two calls of the interrupt handler.
int mono_js_safepoints_per_poll(void);

// Makes the next safepoint call the interrupt handler.
void mono_js_poll_soon(JSContext *context);

// Told of each block asked for, or resized to, at least `Least` bytes. It may not
// allocate from the runtime, which is in the middle of doing so.
typedef struct MonoJsGrowth {
	size_t Least;
	void (*Grew)(struct MonoJsGrowth *self, size_t bytes);
} MonoJsGrowth;

// `JS_NewRuntime`, with `growth` told of its allocations. `growth` outlives the
// runtime.
JSRuntime *mono_js_new_runtime(MonoJsGrowth *growth);

#ifdef __cplusplus
}
#endif

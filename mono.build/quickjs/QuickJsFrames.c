// QuickJS as one unit with the accessors of `QuickJsFrames.h`, which need the
// types `quickjs.c` keeps to itself. `MonoVendor.cmake` builds this file in that
// one's place, so the submodule stays as upstream has it.

#include "QuickJsFrames.h"

#include "quickjs.c"

// QuickJS never hands a frame out, so the two names are one struct.
static JSStackFrame *frame_of(const MonoJsFrame *frame) {
	return (JSStackFrame *)frame;
}

static JSFunctionBytecode *bytecode_of(const MonoJsFrame *frame) {
	return JS_GetFunctionBytecode(frame_of(frame)->cur_func);
}

MonoJsFrame *mono_js_frame(JSContext *context) {
	return (MonoJsFrame *)context->rt->current_stack_frame;
}

MonoJsFrame *mono_js_caller(MonoJsFrame *frame) {
	return (MonoJsFrame *)frame_of(frame)->prev_frame;
}

bool mono_js_frame_is_script(const MonoJsFrame *frame) {
	return bytecode_of(frame) != NULL;
}

MonoJsFrameInfo mono_js_frame_info(JSContext *context, const MonoJsFrame *frame) {
	MonoJsFrameInfo info = {NULL, NULL, 0, 0};
	JSFunctionBytecode *code = bytecode_of(frame);
	info.Name = get_func_name(context, frame_of(frame)->cur_func);
	if (code != NULL && frame_of(frame)->cur_pc != NULL) {
		// The program counter is one past the call.
		info.Line = find_line_num(
			context, code, (uint32_t)(frame_of(frame)->cur_pc - code->byte_code_buf - 1), &info.Column
		);
		if (code->filename) info.File = JS_AtomToCString(context, code->filename);
	}
	return info;
}

#if !defined(JS_CHECK_JSVALUE) && !(defined(JS_NAN_BOXING) && JS_NAN_BOXING)

// A value's tag is 64 bits and QuickJS reads the low 32. An object's is -1, so
// the high half holds the mark's complement and a call, which writes the whole
// field, clears it.
uint32_t mono_js_frame_mark(const MonoJsFrame *frame) {
	return ~(uint32_t)((uint64_t)frame_of(frame)->cur_func.tag >> 32);
}

void mono_js_set_frame_mark(MonoJsFrame *frame, uint32_t mark) {
	JSValue *function = &frame_of(frame)->cur_func;
	function->tag = (int64_t)(((uint64_t)(uint32_t)~mark << 32) | (uint32_t)function->tag);
}

#else

uint32_t mono_js_frame_mark(const MonoJsFrame *frame) {
	(void)frame;
	return 0;
}

void mono_js_set_frame_mark(MonoJsFrame *frame, uint32_t mark) {
	(void)frame;
	(void)mark;
}

#endif

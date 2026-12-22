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

int mono_js_safepoints_per_poll(void) {
	return JS_INTERRUPT_COUNTER_INIT;
}

void mono_js_poll_soon(JSContext *context) {
	context->interrupt_counter = 1;
}

static void *report_growth(MonoJsGrowth *growth, void *block, size_t bytes) {
	if (block != NULL && bytes >= growth->Least) growth->Grew(growth, bytes);
	return block;
}

static void *growth_calloc(void *growth, size_t count, size_t size) {
	return report_growth(growth, js_def_calloc(NULL, count, size), count * size);
}

static void *growth_malloc(void *growth, size_t size) {
	return report_growth(growth, js_def_malloc(NULL, size), size);
}

static void growth_free(void *growth, void *block) {
	(void)growth;
	js_def_free(NULL, block);
}

static void *growth_realloc(void *growth, void *block, size_t size) {
	// The whole size: what the block held is the allocator's to round, and a
	// budget counts the same on every machine.
	return report_growth(growth, js_def_realloc(NULL, block, size), size);
}

JSRuntime *mono_js_new_runtime(MonoJsGrowth *growth) {
	static const JSMallocFunctions functions = {
		growth_calloc, growth_malloc, growth_free, growth_realloc, js__malloc_usable_size
	};
	return JS_NewRuntime2(&functions, growth);
}

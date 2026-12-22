// `debug.traceback`, `debug.addlabel` and the `traceback` library: the twin of
// `LuauTraceback.cpp`, over the frames `QuickJsFrames.h` reads.

#include "JsBindings.hpp"

#include <engine/script/Traceback.hpp>

#include <QuickJsFrames.h>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::script {
	namespace {
		// The bytes of tracebacks one runtime may hold.
		constexpr size_t MAXIMUM_BYTES = 16 * 1024 * 1024;

		// What a `Traceback` object carries, and the count it is part of.
		struct HeldTraceback {
			Traceback Trace;
			std::shared_ptr<size_t> Total;

			HeldTraceback(Traceback trace, std::shared_ptr<size_t> total)
				: Trace(std::move(trace)), Total(std::move(total)) {
				*Total += Trace.Bytes();
			}
			HeldTraceback(const HeldTraceback &) = delete;
			HeldTraceback &operator=(const HeldTraceback &) = delete;
			~HeldTraceback() {
				*Total -= Trace.Bytes();
			}
		};

		void FreeTraceback(JSRuntime *, JSValue value) {
			JSClassID id = 0;
			delete static_cast<HeldTraceback *>(JS_GetAnyOpaque(value, &id));
		}

		// The Traceback in `value`, or null with a TypeError pending.
		Traceback *CheckTraceback(JSContext *context, JSValueConst value) {
			auto *held =
				static_cast<HeldTraceback *>(JS_GetOpaque2(context, value, JsOf(context).TracebackClass));
			return held != nullptr ? &held->Trace : nullptr;
		}

		uint64_t PlaceOf(const MonoJsFrame *frame) {
			return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(frame));
		}

		uint32_t EnsureMark(JsContext &bound, MonoJsFrame *frame) {
			if (mono_js_frame_mark(frame) == 0) mono_js_set_frame_mark(frame, bound.Labels.NextMark());
			return mono_js_frame_mark(frame);
		}

		// The script function that called the running native one, or null.
		MonoJsFrame *CallingFrame(JSContext *context) {
			MonoJsFrame *frame = mono_js_frame(context);
			while (frame != nullptr && !mono_js_frame_is_script(frame))
				frame = mono_js_caller(frame);
			return frame;
		}

		std::string TakeText(JSContext *context, const char *text) {
			std::string taken = text != nullptr ? text : "";
			JS_FreeCString(context, text);
			return taken;
		}

		// Cuts a trailing `:number` off `text`.
		std::optional<int32_t> CutNumber(std::string_view &text) {
			const size_t colon = text.rfind(':');
			if (colon == std::string_view::npos || colon + 1 == text.size()) return std::nullopt;
			int32_t number = 0;
			const char *const end = text.data() + text.size();
			const auto [stop, error] = std::from_chars(text.data() + colon + 1, end, number);
			if (error != std::errc{} || stop != end) return std::nullopt;
			text = text.substr(0, colon);
			return number;
		}

		// Puts the script path, and the line its source map names, in each step.
		void NameSteps(JSContext *context, std::vector<TraceStep> &steps) {
			// A deep recursion repeats one place, and each may read a map file.
			std::unordered_map<std::string, TraceStep> named;
			for (TraceStep &step : steps) {
				if (step.Source.empty() || step.Source == "native") continue;
				const std::string place =
					step.Source + ":" + std::to_string(step.Line) + ":" + std::to_string(step.Column);
				const auto [entry, fresh] = named.try_emplace(place);
				if (fresh) {
					const std::string mapped = NameJsSources(context, place);
					std::string_view rest = mapped;
					const std::optional<int32_t> last = CutNumber(rest);
					const std::optional<int32_t> line = CutNumber(rest);
					// A mapped place has a line and no column.
					entry->second.Source = rest;
					entry->second.Line = line.value_or(last.value_or(0));
					entry->second.Column = line.has_value() ? last.value_or(0) : 0;
				}
				step.Source = entry->second.Source;
				step.Line = entry->second.Line;
				step.Column = entry->second.Column;
			}
		}

		// The running frames from `level` out, where zero is the native function
		// that asks.
		Traceback Capture(JSContext *context, uint32_t level) {
			JsContext &bound = JsOf(context);
			std::vector<MonoJsFrame *> frames;
			for (MonoJsFrame *frame = mono_js_frame(context); frame != nullptr;
				 frame = mono_js_caller(frame)) {
				if (level > 0)
					level--;
				else
					frames.push_back(frame);
			}
			Traceback trace(TraceStyle::JavaScript);
			constexpr size_t KEPT = Traceback::INNER_FRAMES + Traceback::OUTER_FRAMES;
			for (size_t index = 0; index < frames.size(); index++) {
				if (frames.size() > KEPT && index == Traceback::INNER_FRAMES) {
					TraceStep gap;
					gap.Kind = TraceStepKind::Gap;
					gap.Name = std::to_string(frames.size() - KEPT) + " steps left out";
					gap.Thread = "main";
					trace.Steps.push_back(std::move(gap));
					index = frames.size() - Traceback::OUTER_FRAMES;
				}
				MonoJsFrame *const frame = frames[index];
				const MonoJsFrameInfo info = mono_js_frame_info(context, frame);
				TraceStep step;
				step.Name = TakeText(context, info.Name);
				step.Source = TakeText(context, info.File);
				if (step.Source.empty()) step.Source = "native";
				step.Thread = "main";
				step.Line = info.Line > 0 ? info.Line : 0;
				step.Column = info.Column > 0 ? info.Column : 0;
				step.Mark = EnsureMark(bound, frame);
				const auto *labels = bound.Labels.Of(nullptr, PlaceOf(frame), step.Mark);
				AddFrame(trace, std::move(step), labels);
			}
			NameSteps(context, trace.Steps);
			return trace;
		}

		bool HasRoom(JSContext *context, size_t bytes) {
			const size_t &held = *JsOf(context).TracebackBytes;
			if (held + bytes <= MAXIMUM_BYTES) return true;
			JS_RunGC(JS_GetRuntime(context));
			return held + bytes <= MAXIMUM_BYTES;
		}

		// `debug.traceback(message?, level?)`. There is no thread form: every
		// script of a runtime shares one stack.
		JSValue DebugTraceback(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			int32_t level = 1;
			if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
				if (JS_ToInt32(context, &level, argv[1]) < 0) return JS_EXCEPTION;
				if (level < 0) return JS_ThrowRangeError(context, "level can't be negative");
			}
			std::optional<std::string> message;
			if (argc > 0 && !JS_IsUndefined(argv[0]) && !JS_IsNull(argv[0])) {
				size_t length = 0;
				const char *const text = JS_ToCStringLen(context, &length, argv[0]);
				if (text == nullptr) return JS_EXCEPTION;
				message.emplace(text, length);
				JS_FreeCString(context, text);
			}
			Traceback trace = Capture(context, static_cast<uint32_t>(level));
			if (message.has_value()) trace.Say(*message);
			if (!HasRoom(context, trace.Bytes()))
				return JS_ThrowRangeError(context, "too many tracebacks are held");
			JSValue object = JS_NewObjectClass(context, JsOf(context).TracebackClass);
			if (!JS_IsException(object))
				JS_SetOpaque(object, new HeldTraceback(std::move(trace), JsOf(context).TracebackBytes));
			return object;
		}

		// `debug.addlabel(name)`.
		JSValue DebugAddLabel(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc == 0 || !JS_IsString(argv[0])) return JS_ThrowTypeError(context, "a label needs a name");
			size_t length = 0;
			const char *const name = JS_ToCStringLen(context, &length, argv[0]);
			if (name == nullptr) return JS_EXCEPTION;
			MonoJsFrame *const frame = CallingFrame(context);
			if (length > 0 && frame != nullptr) {
				JsContext &bound = JsOf(context);
				const MonoJsFrameInfo info = mono_js_frame_info(context, frame);
				JS_FreeCString(context, info.Name);
				JS_FreeCString(context, info.File);
				bound.Labels.Add(
					nullptr, PlaceOf(frame), EnsureMark(bound, frame), {name, length}, info.Line
				);
			}
			JS_FreeCString(context, name);
			return length > 0 ? JS_UNDEFINED : JS_ThrowTypeError(context, "a label needs a name");
		}

		// Reads an optional label name. Answers `false` with an exception pending.
		bool ReadLabel(JSContext *context, JSValueConst value, std::optional<std::string> &out) {
			if (JS_IsUndefined(value) || JS_IsNull(value)) return true;
			if (!JS_IsString(value)) {
				JS_ThrowTypeError(context, "expected a label's name");
				return false;
			}
			const char *const text = JS_ToCString(context, value);
			if (text == nullptr) return false;
			out = text;
			JS_FreeCString(context, text);
			return true;
		}

		// `Insert`, where `argv` starts at the traceback to copy.
		JSValue InsertInto(JSContext *context, JSValueConst into, int argc, JSValueConst *argv) {
			const auto argument = [&](int index) { return index < argc ? argv[index] : JS_UNDEFINED; };
			Traceback *const target = CheckTraceback(context, into);
			if (target == nullptr) return JS_EXCEPTION;
			const Traceback *const other = CheckTraceback(context, argument(0));
			if (other == nullptr) return JS_EXCEPTION;
			std::optional<TracePlace> at;
			if (JS_IsNumber(argument(1))) {
				double number = 0.0;
				JS_ToFloat64(context, &number, argument(1));
				at = number >= 1 && number <= Traceback::MAXIMUM_STEPS && number == std::floor(number)
						 ? static_cast<size_t>(number)
						 : size_t{0};
			} else {
				std::optional<std::string> name;
				if (!ReadLabel(context, argument(1), name)) return JS_EXCEPTION;
				if (name.has_value()) at = std::move(*name);
			}
			std::optional<std::string> start;
			std::optional<std::string> stop;
			if (!ReadLabel(context, argument(2), start) || !ReadLabel(context, argument(3), stop))
				return JS_EXCEPTION;
			if (!HasRoom(context, other->Bytes()))
				return JS_ThrowRangeError(context, "too many tracebacks are held");

			const MonoJsFrame *const frame = CallingFrame(context);
			const size_t before = target->Bytes();
			const std::string refusal =
				target->Insert(*other, frame != nullptr ? mono_js_frame_mark(frame) : 0, at, start, stop);
			*JsOf(context).TracebackBytes += target->Bytes() - before;
			if (!refusal.empty()) return JS_ThrowRangeError(context, "%s", refusal.c_str());
			return JS_DupValue(context, into);
		}

		JSValue TracebackInsert(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 2) return JS_ThrowTypeError(context, "traceback.insert needs two tracebacks");
			return InsertInto(context, argv[0], argc - 1, argv + 1);
		}

		JSValue TracebackInsertMember(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			return InsertInto(context, self, argc, argv);
		}

		JSValue TracebackText(JSContext *context, JSValueConst self, int, JSValueConst *) {
			const Traceback *const trace = CheckTraceback(context, self);
			if (trace == nullptr) return JS_EXCEPTION;
			const std::string text = trace->Text();
			return JS_NewStringLen(context, text.data(), text.size());
		}

		JSValue TracebackLength(JSContext *context, JSValueConst self) {
			const JSValue text = TracebackText(context, self, 0, nullptr);
			if (JS_IsException(text)) return text;
			const JSValue length = JS_GetPropertyStr(context, text, "length");
			JS_FreeValue(context, text);
			return length;
		}

		JSValue TracebackMessage(JSContext *context, JSValueConst self) {
			const Traceback *const trace = CheckTraceback(context, self);
			if (trace == nullptr) return JS_EXCEPTION;
			return trace->Message.has_value()
					   ? JS_NewStringLen(context, trace->Message->data(), trace->Message->size())
					   : JS_NULL;
		}

		// The steps as a frozen array of frozen objects.
		JSValue TracebackSteps(JSContext *context, JSValueConst self) {
			const Traceback *const trace = CheckTraceback(context, self);
			if (trace == nullptr) return JS_EXCEPTION;
			JSValue list = JS_NewArray(context);
			for (size_t index = 0; index < trace->Steps.size(); index++) {
				const TraceStep &step = trace->Steps[index];
				JSValue entry = JS_NewObject(context);
				const auto text = [&](const char *key, std::string_view value) {
					JS_SetPropertyStr(
						context, entry, key, JS_NewStringLen(context, value.data(), value.size())
					);
				};
				text("Kind", Describe(step.Kind));
				text("Source", step.Source);
				text("Name", step.Name);
				text("Thread", step.Thread);
				JS_SetPropertyStr(context, entry, "Line", JS_NewInt32(context, step.Line));
				JS_SetPropertyStr(
					context, entry, "Depth", JS_NewInt32(context, static_cast<int32_t>(step.Depth))
				);
				JS_FreezeObject(context, entry);
				JS_SetPropertyUint32(context, list, static_cast<uint32_t>(index), entry);
			}
			JS_FreezeObject(context, list);
			return list;
		}

		JSValue TracebackIterate(JSContext *context, JSValueConst self, int, JSValueConst *) {
			const JSValue steps = TracebackSteps(context, self);
			if (JS_IsException(steps)) return steps;
			const JSAtom name = JS_NewAtom(context, "values");
			const JSValue iterator = JS_Invoke(context, steps, name, 0, nullptr);
			JS_FreeAtom(context, name);
			JS_FreeValue(context, steps);
			return iterator;
		}
	}

	bool IsJsTraceback(JSContext *context, JSValueConst value) {
		return JS_GetOpaque(value, JsOf(context).TracebackClass) != nullptr;
	}

	void InstallJsTraceback(JSContext *context, JSValueConst global, JSValueConst debug) {
		JsContext &bound = JsOf(context);
		JSRuntime *const runtime = JS_GetRuntime(context);
		JSClassDef definition{};
		definition.class_name = "Traceback";
		definition.finalizer = FreeTraceback;
		JS_NewClassID(runtime, &bound.TracebackClass);
		JS_NewClass(runtime, bound.TracebackClass, &definition);

		static const JSCFunctionListEntry members[] = {
			JS_CGETSET_DEF("Message", TracebackMessage, nullptr),
			JS_CGETSET_DEF("Steps", TracebackSteps, nullptr),
			JS_CGETSET_DEF("length", TracebackLength, nullptr),
			JS_CFUNC_DEF("insert", 1, TracebackInsertMember),
			JS_CFUNC_DEF("toString", 0, TracebackText),
			JS_CFUNC_DEF("valueOf", 0, TracebackText),
			JS_CFUNC_DEF("toJSON", 0, TracebackText),
			JS_CFUNC_DEF("[Symbol.iterator]", 0, TracebackIterate),
		};
		// The prototype inherits every string method, and each reads its subject
		// through `toString`, so code that treats a traceback as text still works.
		const JSValue string = JS_GetPropertyStr(context, global, "String");
		const JSValue strings = JS_GetPropertyStr(context, string, "prototype");
		const JSValue prototype = JS_NewObjectProto(context, strings);
		JS_SetPropertyFunctionList(context, prototype, members, static_cast<int>(std::size(members)));
		JS_PreventExtensions(context, prototype);
		JS_SetClassProto(context, bound.TracebackClass, prototype);
		JS_FreeValue(context, strings);
		JS_FreeValue(context, string);

		static const JSCFunctionListEntry functions[] = {
			JS_CFUNC_DEF("traceback", 2, DebugTraceback),
			JS_CFUNC_DEF("addlabel", 1, DebugAddLabel),
		};
		JS_SetPropertyFunctionList(context, debug, functions, static_cast<int>(std::size(functions)));

		static const JSCFunctionListEntry library[] = {JS_CFUNC_DEF("insert", 5, TracebackInsert)};
		const JSValue table = JS_NewObject(context);
		JS_SetPropertyFunctionList(context, table, library, static_cast<int>(std::size(library)));
		JS_PreventExtensions(context, table);
		JS_SetPropertyStr(context, global, "traceback", table);
	}
}

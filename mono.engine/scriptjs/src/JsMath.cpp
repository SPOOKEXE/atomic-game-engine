// The engine's `math` global in JavaScript, see `script/MathLibrary.hpp`.
//
// Half of a pair with `scriptluau/src/LuauMath.cpp`: this file is only how a
// JavaScript argument is read and a result made. It sits beside the language's
// own `Math`, which is left alone.
//
// A buffer is an `ArrayBuffer` or a typed-array view (the bytes it covers), so
// a `Float32Array` an author fills is passed as it is; a buffer answered is an
// `ArrayBuffer`. A wrong argument throws.
//
// @tier L10 · shared

#include "JsBindings.hpp"

#include <engine/script/MathLibrary.hpp>

#include <array>
#include <cmath>

namespace engine::script {

	namespace {
		// What `Fail` throws once the error is on the context, for `EnterMath`
		// to catch before QuickJS's C frames.
		struct MathRaised {};

		class JsMathCall {
		  public:
			JsMathCall(JSContext *context, int argc, JSValueConst *argv)
				: Context(context), Argc(argc), Argv(argv) {}
			JsMathCall(const JsMathCall &) = delete;
			JsMathCall &operator=(const JsMathCall &) = delete;
			~JsMathCall() {
				Drop(Reads);
				while (Made > 0)
					JS_FreeValue(Context, Results[size_t(--Made)]);
			}

			bool Absent(int slot) const {
				const JSValueConst value = At(slot);
				return JS_IsUndefined(value) || JS_IsNull(value);
			}
			core::Vector3 Vector(int slot) {
				const core::Vector3 *value = AsVector3(Context, At(slot));
				if (value == nullptr) throw MathRaised{};
				return *value;
			}
			core::CFrame Frame(int slot) {
				const core::CFrame *value = AsCFrame(Context, At(slot));
				if (value == nullptr) throw MathRaised{};
				return *value;
			}
			double Number(int slot) {
				double value = 0;
				if (!JS_IsNumber(At(slot)) || JS_ToFloat64(Context, &value, At(slot)) != 0)
					Fail(slot, "a number");
				return value;
			}
			uint32_t Count(int slot) {
				uint64_t out = 0;
				if (!Whole(slot, 4294967295.0, out)) Fail(slot, "a whole number from 0 to 2^32 - 1");
				return uint32_t(out);
			}
			bool Flag(int slot, bool fallback) {
				return Absent(slot) ? fallback : JS_ToBool(Context, At(slot)) == 1;
			}
			std::string Text(int slot) {
				std::string out;
				if (!TryText(slot, out)) Fail(slot, "a string");
				return out;
			}

			bool IsBytes(int slot) const {
				return JS_IsArrayBuffer(At(slot)) || JS_GetTypedArrayType(At(slot)) >= 0;
			}
			bool IsTable(int slot) const {
				return JS_IsObject(At(slot));
			}
			core::math::Bytes Stream(int slot) {
				const JSValueConst value = At(slot);
				size_t length = 0;
				if (JS_IsArrayBuffer(value)) {
					uint8_t *data = JS_GetArrayBuffer(Context, &length, value);
					if (data == nullptr && length != 0) throw MathRaised{};
					return {reinterpret_cast<std::byte *>(data), length};
				}
				if (!IsBytes(slot)) Fail(slot, "an ArrayBuffer or a typed array");
				size_t offset = 0, element = 0, held = 0;
				const JSValue backing = JS_GetTypedArrayBuffer(Context, value, &offset, &length, &element);
				if (JS_IsException(backing)) throw MathRaised{};
				uint8_t *data = JS_GetArrayBuffer(Context, &held, backing);
				JS_FreeValue(Context, backing);
				if (data == nullptr || offset + length > held) Fail(slot, "an ArrayBuffer or a typed array");
				return {reinterpret_cast<std::byte *>(data + offset), length};
			}

			bool Whole(int slot, double most, uint64_t &out) const {
				return WholeOf(At(slot), most, out);
			}
			bool TryText(int slot, std::string &out) const {
				if (!JS_IsString(At(slot))) return false;
				size_t length = 0;
				const char *text = JS_ToCStringLen(Context, &length, At(slot));
				if (text == nullptr) throw MathRaised{};
				out.assign(text, length);
				JS_FreeCString(Context, text);
				return true;
			}
			template <class T> bool List(int slot, std::vector<T> &out) {
				if (!JS_IsArray(At(slot))) return false;
				const JSValue size = JS_GetPropertyStr(Context, At(slot), "length");
				uint64_t length = 0;
				const bool sized = WholeOf(size, 4294967295.0, length);
				JS_FreeValue(Context, size);
				if (!sized) return false;
				// Grown as it is read: a sparse array's length is only a claim.
				out.reserve(size_t(std::min<uint64_t>(length, 65536)));
				for (uint64_t at = 0; at < length; ++at) {
					const JSValue value = JS_GetPropertyUint32(Context, At(slot), uint32_t(at));
					T element{};
					const bool read = Element(value, element);
					JS_FreeValue(Context, value);
					if (!read) return false;
					out.push_back(element);
				}
				return true;
			}

			int Get(int slot, const char *name) {
				if (!IsTable(slot)) Fail(slot, "a record");
				if (size_t(Reads) == Fields.size()) Fail("a record is nested too deeply");
				const JSValue value = JS_GetPropertyStr(Context, At(slot), name);
				if (JS_IsException(value)) throw MathRaised{};
				Fields[size_t(Reads)] = value;
				Field = name;
				return FIELD_SLOTS + Reads++;
			}
			void Drop(int count) {
				for (; count > 0; --count)
					JS_FreeValue(Context, Fields[size_t(--Reads)]);
			}

			[[noreturn]] void Fail(int slot, const char *expected) {
				if (slot >= FIELD_SLOTS)
					JS_ThrowTypeError(Context, "%s: expected %s", Field, expected);
				else
					JS_ThrowTypeError(Context, "argument %d: expected %s", slot + 1, expected);
				throw MathRaised{};
			}
			[[noreturn]] void Fail(const char *message) {
				JS_ThrowTypeError(Context, "%s", message);
				throw MathRaised{};
			}

			void Push(double value) {
				Keep(JS_NewFloat64(Context, value));
			}
			void Push(bool value) {
				Keep(JS_NewBool(Context, value));
			}
			void Push(std::string_view value) {
				Keep(JS_NewStringLen(Context, value.data(), value.size()));
			}
			void Push(const core::Vector3 &value) {
				Keep(MakeVector3(Context, value));
			}
			void Push(const core::CFrame &value) {
				Keep(MakeCFrame(Context, value));
			}
			void PushBytes(core::math::ConstBytes bytes) {
				Keep(JS_NewArrayBufferCopy(
					Context, reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size()
				));
			}

			void NewList(size_t) {
				Keep(JS_NewArray(Context));
			}
			void NewRecord(int) {
				Keep(JS_NewObject(Context));
			}
			void SetItem(size_t index) {
				const JSValue value = Results[size_t(--Made)];
				if (JS_SetPropertyUint32(Context, Results[size_t(Made - 1)], uint32_t(index), value) < 0)
					throw MathRaised{};
			}
			void SetField(const char *name) {
				const JSValue value = Results[size_t(--Made)];
				if (JS_SetPropertyStr(Context, Results[size_t(Made - 1)], name, value) < 0)
					throw MathRaised{};
			}

			// The newest `count` results as the one value JavaScript returns.
			JSValue Answer(int count) {
				if (count == 0) return JS_NULL;
				if (count == 1) return Results[size_t(--Made)];
				const int first = Made - count;
				const JSValue out = JS_NewArray(Context);
				for (int at = 0; at < count; ++at)
					JS_SetPropertyUint32(Context, out, uint32_t(at), Results[size_t(first + at)]);
				Made = first;
				return out;
			}

		  private:
			// A field read from a record is a slot past any argument.
			static constexpr int FIELD_SLOTS = 64;

			JSValueConst At(int slot) const {
				if (slot >= FIELD_SLOTS) return Fields[size_t(slot - FIELD_SLOTS)];
				return slot < Argc ? Argv[slot] : JS_UNDEFINED;
			}

			void Keep(JSValue value) {
				if (JS_IsException(value)) throw MathRaised{};
				if (size_t(Made) == Results.size()) {
					JS_FreeValue(Context, value);
					Fail("a result is nested too deeply");
				}
				Results[size_t(Made++)] = value;
			}

			bool WholeOf(JSValueConst from, double most, uint64_t &out) const {
				double value = 0;
				if (!JS_IsNumber(from) || JS_ToFloat64(Context, &value, from) != 0 || !(value >= 0.0) ||
					value > most || std::floor(value) != value)
					return false;
				out = uint64_t(value);
				return true;
			}

			bool Element(JSValueConst value, core::Vector3 &out) {
				return Taken(AsVector3(Context, value), out);
			}
			bool Element(JSValueConst value, core::CFrame &out) {
				return Taken(AsCFrame(Context, value), out);
			}
			bool Element(JSValueConst value, float &out) {
				double number = 0;
				if (!JS_IsNumber(value) || JS_ToFloat64(Context, &number, value) != 0) return false;
				out = float(number);
				return true;
			}
			bool Element(JSValueConst value, uint32_t &out) {
				uint64_t number = 0;
				if (!WholeOf(value, 4294967295.0, number)) return false;
				out = uint32_t(number);
				return true;
			}
			// A miss leaves the type error on the context; the caller has its own.
			template <class T> bool Taken(const T *value, T &out) {
				if (value == nullptr) {
					JS_FreeValue(Context, JS_GetException(Context));
					return false;
				}
				out = *value;
				return true;
			}

			JSContext *Context;
			int Argc;
			JSValueConst *Argv;
			std::array<JSValue, 8> Fields{};
			std::array<JSValue, 8> Results{};
			int Reads = 0;
			int Made = 0;
			// The field read last, to name in an error about it.
			const char *Field = "";
		};

		template <int (*Body)(JsMathCall &)>
		JSValue EnterMath(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			try {
				JsMathCall call(context, argc, argv);
				return call.Answer(Body(call));
			} catch (const MathRaised &) {
				return JS_EXCEPTION;
			} catch (...) {
				// QuickJS is C: nothing may unwind past here.
				return JS_ThrowInternalError(context, "a math function failed");
			}
		}

		class JsMathHost {
		  public:
			JsMathHost(JSContext *context, JSValue math) : Context(context), Math(math) {}

			template <class Functions> void Group(const char *name, Functions &&functions) {
				Filling = JS_NewObject(Context);
				functions();
				JS_FreezeObject(Context, Filling);
				JS_SetPropertyStr(Context, Math, name, Filling);
			}
			template <int (*Body)(JsMathCall &), int Arity> void Add(const char *name) {
				JS_SetPropertyStr(
					Context, Filling, name, JS_NewCFunction(Context, EnterMath<Body>, name, Arity)
				);
			}

		  private:
			JSContext *Context;
			JSValue Math;
			JSValue Filling = JS_UNDEFINED;
		};
	}

	void InstallJsMathLibrary(JSContext *context, JSValueConst global) {
		const JSValue math = JS_NewObject(context);
		JsMathHost host(context, math);
		mathlib::Install<JsMathCall>(host);
		JS_FreezeObject(context, math);
		JS_SetPropertyStr(context, global, "math", math);
	}
}

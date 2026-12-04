// The `Spline` datatype, in JavaScript.
//
// Half of a pair with `scriptluau/src/LuauSpline.cpp`, with the same members:
// `Spline.new(points, kind?, closed?)`, read-only Kind, Closed, Points, Length
// and SegmentCount, and the curve methods. Indices are not exposed, so nothing
// here is one-based or zero-based.
//
// @tier L10 · shared

#include "JsBindings.hpp"
#include "JsContext.hpp"

#include <engine/core/types/Spline.hpp>

#include <cmath>
#include <iterator>
#include <string>
#include <vector>

namespace engine::script {

	namespace {
		using core::Spline;
		using core::SplineKind;
		using core::Vector3;

		JSValueConst Arg(int argc, JSValueConst *argv, int index) {
			return index < argc ? argv[index] : JS_UNDEFINED;
		}

		Spline *Self(JSContext *context, JSValueConst self) {
			return static_cast<Spline *>(JS_GetOpaque2(context, self, JsOf(context).SplineClass));
		}

		JSValue Make(JSContext *context, const Spline &spline) {
			JSValue object = JS_NewObjectClass(context, int(JsOf(context).SplineClass));
			if (JS_IsException(object)) return object;
			JS_SetOpaque(object, new Spline(spline));
			return object;
		}

		void Free(JSRuntime *, JSValue value) {
			JSClassID id = 0;
			delete static_cast<Spline *>(JS_GetAnyOpaque(value, &id));
		}

		bool Number(JSContext *context, JSValueConst value, float &out) {
			double number = 0;
			if (!JS_IsNumber(value) || JS_ToFloat64(context, &number, value) != 0) {
				JS_ThrowTypeError(context, "expected a number");
				return false;
			}
			out = float(number);
			return true;
		}

#define SELF                                                                                                 \
	const Spline *spline = Self(context, self);                                                              \
	if (spline == nullptr) return JS_EXCEPTION
#define NUMBER(name, index)                                                                                  \
	float name = 0;                                                                                          \
	if (!Number(context, Arg(argc, argv, index), name)) return JS_EXCEPTION

		JSValue New(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const JSValueConst list = Arg(argc, argv, 0);
			if (!JS_IsArray(list))
				return JS_ThrowTypeError(context, "Spline.new: expected an array of Vector3");
			JSValue lengthValue = JS_GetPropertyStr(context, list, "length");
			uint32_t length = 0;
			JS_ToUint32(context, &length, lengthValue);
			JS_FreeValue(context, lengthValue);
			std::vector<Vector3> points;
			for (uint32_t i = 0; i < length && i <= core::SPLINE_CAPACITY; ++i) {
				JSValue item = JS_GetPropertyUint32(context, list, i);
				const Vector3 *point = AsVector3(context, item);
				const Vector3 copy = point ? *point : Vector3();
				JS_FreeValue(context, item);
				if (point == nullptr) return JS_EXCEPTION;
				points.push_back(copy);
			}
			SplineKind kind = SplineKind::CatmullRom;
			const JSValueConst kindValue = Arg(argc, argv, 1);
			if (!JS_IsUndefined(kindValue) && !JS_IsNull(kindValue)) {
				core::Name member;
				if (!ReadJsEnumValue(context, kindValue, core::Name("SplineKind"), member))
					return JS_ThrowTypeError(context, "Spline.new: expected an Enum.SplineKind or its name");
				for (size_t k = 0; k < core::SPLINE_KIND_COUNT; ++k)
					if (core::Describe(SplineKind(k)) == member.Text()) kind = SplineKind(k);
			}
			const JSValueConst closedValue = Arg(argc, argv, 2);
			const bool closed = JS_IsBool(closedValue) && JS_VALUE_GET_BOOL(closedValue);
			const char *failure = nullptr;
			const auto spline = Spline::Make(kind, points, closed, failure);
			if (!spline) return JS_ThrowRangeError(context, "Spline.new: %s", failure);
			return Make(context, *spline);
		}

		JSValue Kind(JSContext *context, JSValueConst self) {
			SELF;
			return MakeJsEnumItem(
				context, core::Name("SplineKind"), core::Name(core::Describe(spline->Kind))
			);
		}

		JSValue Closed(JSContext *context, JSValueConst self) {
			SELF;
			return JS_NewBool(context, spline->Closed);
		}

		JSValue Length(JSContext *context, JSValueConst self) {
			SELF;
			return JS_NewFloat64(context, spline->Length());
		}

		JSValue SegmentCount(JSContext *context, JSValueConst self) {
			SELF;
			return JS_NewUint32(context, uint32_t(spline->SegmentCount()));
		}

		JSValue Points(JSContext *context, JSValueConst self) {
			SELF;
			JSValue out = JS_NewArray(context);
			for (uint32_t i = 0; i < spline->Count; ++i)
				JS_SetPropertyUint32(context, out, i, MakeVector3(context, spline->Points[i]));
			return out;
		}

		JSValue Position(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			SELF;
			NUMBER(t, 0);
			return MakeVector3(context, spline->Position(t));
		}

		JSValue Tangent(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			SELF;
			NUMBER(t, 0);
			return MakeVector3(context, spline->Tangent(t));
		}

		JSValue FrameAt(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			SELF;
			NUMBER(t, 0);
			Vector3 up(0, 1, 0);
			const JSValueConst upValue = Arg(argc, argv, 1);
			if (!JS_IsUndefined(upValue) && !JS_IsNull(upValue)) {
				const Vector3 *given = AsVector3(context, upValue);
				if (given == nullptr) return JS_EXCEPTION;
				up = *given;
			}
			return MakeCFrame(context, spline->FrameAt(t, up));
		}

		JSValue PositionAtDistance(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			SELF;
			NUMBER(distance, 0);
			return MakeVector3(context, spline->Position(spline->ParameterAtDistance(distance)));
		}

		JSValue ParameterAtDistance(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			SELF;
			NUMBER(distance, 0);
			return JS_NewFloat64(context, spline->ParameterAtDistance(distance));
		}

		JSValue DistanceAtParameter(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			SELF;
			NUMBER(t, 0);
			return JS_NewFloat64(context, spline->DistanceAtParameter(t));
		}

		JSValue ClosestParameter(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			SELF;
			const Vector3 *point = AsVector3(context, Arg(argc, argv, 0));
			if (point == nullptr) return JS_EXCEPTION;
			return JS_NewFloat64(context, spline->ClosestParameter(*point));
		}

		JSValue Sample(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			SELF;
			NUMBER(count, 0);
			if (!(count >= 2) || count > 100000 || std::floor(count) != count)
				return JS_ThrowRangeError(context, "Sample: expected a whole number from 2 to 100000");
			JSValue out = JS_NewArray(context);
			for (uint32_t i = 0; i < uint32_t(count); ++i) {
				const float distance = spline->Length() * float(i) / (count - 1);
				JS_SetPropertyUint32(
					context,
					out,
					i,
					MakeVector3(context, spline->Position(spline->ParameterAtDistance(distance)))
				);
			}
			return out;
		}

		JSValue Equals(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			SELF;
			const Spline *other =
				static_cast<Spline *>(JS_GetOpaque(Arg(argc, argv, 0), JsOf(context).SplineClass));
			return JS_NewBool(context, other != nullptr && *spline == *other);
		}

		JSValue ToString(JSContext *context, JSValueConst self, int, JSValueConst *) {
			SELF;
			const std::string text = "Spline(" + std::string(core::Describe(spline->Kind)) + ", " +
									 std::to_string(spline->Count) + " points" +
									 (spline->Closed ? ", closed)" : ")");
			return JS_NewStringLen(context, text.data(), text.size());
		}

#undef SELF
#undef NUMBER

		const JSCFunctionListEntry MEMBERS[] = {
			JS_CGETSET_DEF("Kind", Kind, nullptr),
			JS_CGETSET_DEF("Closed", Closed, nullptr),
			JS_CGETSET_DEF("Length", Length, nullptr),
			JS_CGETSET_DEF("SegmentCount", SegmentCount, nullptr),
			JS_CGETSET_DEF("Points", Points, nullptr),
			JS_CFUNC_DEF("Position", 1, Position),
			JS_CFUNC_DEF("Tangent", 1, Tangent),
			JS_CFUNC_DEF("FrameAt", 2, FrameAt),
			JS_CFUNC_DEF("PositionAtDistance", 1, PositionAtDistance),
			JS_CFUNC_DEF("ParameterAtDistance", 1, ParameterAtDistance),
			JS_CFUNC_DEF("DistanceAtParameter", 1, DistanceAtParameter),
			JS_CFUNC_DEF("ClosestParameter", 1, ClosestParameter),
			JS_CFUNC_DEF("Sample", 1, Sample),
			JS_CFUNC_DEF("Equals", 1, Equals),
			JS_CFUNC_DEF("toString", 0, ToString),
		};

		const JSCFunctionListEntry CONSTRUCTORS[] = {JS_CFUNC_DEF("new", 3, New)};
	}

	void InstallJsSpline(JSContext *context, JSValueConst global) {
		static JSClassDef definition = {"Spline", Free, nullptr, nullptr, nullptr};
		JsContext &bound = JsOf(context);
		JSRuntime *runtime = JS_GetRuntime(context);
		JS_NewClassID(runtime, &bound.SplineClass);
		JS_NewClass(runtime, bound.SplineClass, &definition);
		JSValue proto = JS_NewObject(context);
		JS_SetPropertyFunctionList(context, proto, MEMBERS, int(std::size(MEMBERS)));
		JS_SetClassProto(context, bound.SplineClass, proto);
		JSValue table = JS_NewObject(context);
		JS_SetPropertyFunctionList(context, table, CONSTRUCTORS, int(std::size(CONSTRUCTORS)));
		JS_PreventExtensions(context, table);
		JS_SetPropertyStr(context, global, "Spline", table);
	}
}

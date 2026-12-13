// The `Triangle` global, in JavaScript.
//
// Half of a pair with `scriptluau/src/LuauGeometry.cpp`. A stream is an
// `ArrayBuffer` or a typed-array view; a tree comes back as an `ArrayBuffer`.
// Where Luau returns several values this returns an object (or an array of
// three weights for `ClosestBarycentric`), and a miss is `null`.
//
// @tier L10 · shared

#include "JsBindings.hpp"

#include <engine/core/math/Raycast.hpp>
#include <engine/core/math/TriangleTree.hpp>
#include <engine/core/math/Triangles.hpp>

#include <cmath>
#include <iterator>
#include <optional>

namespace engine::script {

	namespace {
		namespace geo = core::math::tree;
		using core::Vector3;

		JSValueConst Arg(int argc, JSValueConst *argv, int index) {
			return index < argc ? argv[index] : JS_UNDEFINED;
		}

		// The bytes `value` covers, or `nullopt` with an exception pending.
		std::optional<core::math::ConstBytes> Stream(JSContext *context, JSValueConst value) {
			size_t length = 0;
			if (JS_IsArrayBuffer(value)) {
				uint8_t *data = JS_GetArrayBuffer(context, &length, value);
				if (data == nullptr && length != 0) return std::nullopt;
				return core::math::ConstBytes(reinterpret_cast<const std::byte *>(data), length);
			}
			size_t offset = 0, element = 0;
			JSValue backing = JS_GetTypedArrayBuffer(context, value, &offset, &length, &element);
			if (JS_IsException(backing)) {
				JS_FreeValue(context, JS_GetException(context));
				JS_ThrowTypeError(context, "expected an ArrayBuffer or a typed array");
				return std::nullopt;
			}
			size_t backingLength = 0;
			uint8_t *base = JS_GetArrayBuffer(context, &backingLength, backing);
			JS_FreeValue(context, backing);
			if (base == nullptr || offset + length > backingLength) {
				JS_ThrowTypeError(context, "expected an ArrayBuffer or a typed array");
				return std::nullopt;
			}
			return core::math::ConstBytes(reinterpret_cast<const std::byte *>(base + offset), length);
		}

		std::optional<core::math::ConstBytes> Tree(JSContext *context, JSValueConst value) {
			const auto tree = Stream(context, value);
			if (tree && !geo::IsTree(*tree)) {
				JS_ThrowTypeError(context, "expected a tree from Triangle.BuildTree");
				return std::nullopt;
			}
			return tree;
		}

		// An absent number is `fallback`.
		bool Number(JSContext *context, JSValueConst value, float fallback, float &out) {
			if (JS_IsUndefined(value) || JS_IsNull(value)) {
				out = fallback;
				return true;
			}
			double number = 0;
			if (!JS_IsNumber(value) || JS_ToFloat64(context, &number, value) != 0) {
				JS_ThrowTypeError(context, "expected a number");
				return false;
			}
			out = float(number);
			return true;
		}

		bool Flag(JSValueConst value, bool fallback) {
			return JS_IsBool(value) ? JS_VALUE_GET_BOOL(value) : fallback;
		}

		JSValue Hit(JSContext *context, const geo::Hit &hit) {
			JSValue out = JS_NewObject(context);
			JS_SetPropertyStr(context, out, "Triangle", JS_NewUint32(context, hit.Triangle));
			JS_SetPropertyStr(context, out, "Distance", JS_NewFloat64(context, hit.Distance));
			JS_SetPropertyStr(context, out, "Position", MakeVector3(context, hit.Position));
			JS_SetPropertyStr(context, out, "A", JS_NewFloat64(context, hit.Weights.A));
			JS_SetPropertyStr(context, out, "B", JS_NewFloat64(context, hit.Weights.B));
			JS_SetPropertyStr(context, out, "C", JS_NewFloat64(context, hit.Weights.C));
			return out;
		}

#define VEC(name, index)                                                                                     \
	const Vector3 *name##Pointer = AsVector3(context, Arg(argc, argv, index));                               \
	if (name##Pointer == nullptr) return JS_EXCEPTION;                                                       \
	const Vector3 name = *name##Pointer
#define NUMBER(name, index, fallback)                                                                        \
	float name = 0;                                                                                          \
	if (!Number(context, Arg(argc, argv, index), fallback, name)) return JS_EXCEPTION
#define TREE(name, index)                                                                                    \
	const std::optional<core::math::ConstBytes> name = Tree(context, Arg(argc, argv, index));                \
	if (!name) return JS_EXCEPTION

		constexpr float HUGE_LIMIT = INFINITY;

		JSValue ClosestBarycentric(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			VEC(p, 0);
			VEC(a, 1);
			VEC(b, 2);
			VEC(c, 3);
			const core::math::Barycentric w = core::math::triangles::Closest(p, {a, b, c}).Weights;
			JSValue out = JS_NewArray(context);
			JS_SetPropertyUint32(context, out, 0, JS_NewFloat64(context, w.A));
			JS_SetPropertyUint32(context, out, 1, JS_NewFloat64(context, w.B));
			JS_SetPropertyUint32(context, out, 2, JS_NewFloat64(context, w.C));
			return out;
		}

		JSValue Closest(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			VEC(p, 0);
			VEC(a, 1);
			VEC(b, 2);
			VEC(c, 3);
			const core::math::Barycentric w = core::math::triangles::Closest(p, {a, b, c}).Weights;
			const Vector3 q = core::math::triangles::Evaluate({a, b, c}, w);
			JSValue out = JS_NewObject(context);
			JS_SetPropertyStr(context, out, "Position", MakeVector3(context, q));
			JS_SetPropertyStr(context, out, "A", JS_NewFloat64(context, w.A));
			JS_SetPropertyStr(context, out, "B", JS_NewFloat64(context, w.B));
			JS_SetPropertyStr(context, out, "C", JS_NewFloat64(context, w.C));
			JS_SetPropertyStr(
				context, out, "DistanceSquared", JS_NewFloat64(context, (q - p).MagnitudeSquared())
			);
			return out;
		}

		JSValue Evaluate(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			VEC(a, 0);
			VEC(b, 1);
			VEC(c, 2);
			NUMBER(wa, 3, 0);
			NUMBER(wb, 4, 0);
			NUMBER(wc, 5, 0);
			return MakeVector3(context, core::math::triangles::Evaluate({a, b, c}, {wa, wb, wc}));
		}

		JSValue Normal(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			VEC(a, 0);
			VEC(b, 1);
			VEC(c, 2);
			return MakeVector3(context, core::math::triangles::Normal({a, b, c}));
		}

		JSValue Area(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			VEC(a, 0);
			VEC(b, 1);
			VEC(c, 2);
			return JS_NewFloat64(context, core::math::triangles::Area({a, b, c}));
		}

		JSValue Raycast(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			VEC(origin, 0);
			VEC(direction, 1);
			VEC(a, 2);
			VEC(b, 3);
			VEC(c, 4);
			NUMBER(limit, 5, HUGE_LIMIT);
			const auto hit = core::math::raycast::Triangle(
				{origin, direction}, {a, b, c}, limit, Flag(Arg(argc, argv, 6), true)
			);
			if (!hit) return JS_NULL;
			JSValue out = JS_NewObject(context);
			JS_SetPropertyStr(context, out, "Distance", JS_NewFloat64(context, hit->Distance));
			JS_SetPropertyStr(context, out, "A", JS_NewFloat64(context, hit->Weights.A));
			JS_SetPropertyStr(context, out, "B", JS_NewFloat64(context, hit->Weights.B));
			JS_SetPropertyStr(context, out, "C", JS_NewFloat64(context, hit->Weights.C));
			return out;
		}

		JSValue BuildTree(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const auto positions = Stream(context, Arg(argc, argv, 0));
			if (!positions) return JS_EXCEPTION;
			const auto triangles = Stream(context, Arg(argc, argv, 1));
			if (!triangles) return JS_EXCEPTION;
			double count = 0;
			const JSValueConst countValue = Arg(argc, argv, 2);
			if (!JS_IsNumber(countValue) || JS_ToFloat64(context, &count, countValue) != 0 ||
				!(count >= 0.0) || count > 4294967295.0 || std::floor(count) != count) {
				return JS_ThrowTypeError(context, "expected a whole number from 0 to 2^32 - 1");
			}
			const auto tree = geo::Build(*positions, *triangles, uint32_t(count));
			if (!tree) return JS_NULL;
			return JS_NewArrayBufferCopy(
				context, reinterpret_cast<const uint8_t *>(tree->data()), tree->size()
			);
		}

		JSValue TreeTriangleCount(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			TREE(tree, 0);
			return JS_NewUint32(context, geo::TriangleCount(*tree));
		}

		JSValue CastTree(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			TREE(tree, 0);
			VEC(origin, 1);
			VEC(direction, 2);
			NUMBER(limit, 3, HUGE_LIMIT);
			const auto hit = geo::Cast(*tree, origin, direction, limit, Flag(Arg(argc, argv, 4), true));
			return hit ? Hit(context, *hit) : JS_NULL;
		}

		JSValue CastTreeAll(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			TREE(tree, 0);
			VEC(origin, 1);
			VEC(direction, 2);
			NUMBER(limit, 3, HUGE_LIMIT);
			const auto hits = geo::CastAll(*tree, origin, direction, limit, Flag(Arg(argc, argv, 4), true));
			JSValue out = JS_NewArray(context);
			for (size_t i = 0; i < hits.size(); ++i)
				JS_SetPropertyUint32(context, out, uint32_t(i), Hit(context, hits[i]));
			return out;
		}

		JSValue NearestInTree(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			TREE(tree, 0);
			VEC(point, 1);
			NUMBER(limit, 2, HUGE_LIMIT);
			const auto hit = geo::Closest(*tree, point, limit);
			return hit ? Hit(context, *hit) : JS_NULL;
		}

#undef VEC
#undef NUMBER
#undef TREE

		const JSCFunctionListEntry FUNCTIONS[] = {
			JS_CFUNC_DEF("ClosestBarycentric", 4, ClosestBarycentric),
			JS_CFUNC_DEF("Closest", 4, Closest),
			JS_CFUNC_DEF("Evaluate", 6, Evaluate),
			JS_CFUNC_DEF("Normal", 3, Normal),
			JS_CFUNC_DEF("Area", 3, Area),
			JS_CFUNC_DEF("Raycast", 7, Raycast),
			JS_CFUNC_DEF("BuildTree", 3, BuildTree),
			JS_CFUNC_DEF("TreeTriangleCount", 1, TreeTriangleCount),
			JS_CFUNC_DEF("CastTree", 5, CastTree),
			JS_CFUNC_DEF("CastTreeAll", 5, CastTreeAll),
			JS_CFUNC_DEF("NearestInTree", 3, NearestInTree),
		};
	}

	void InstallJsGeometry(JSContext *context, JSValueConst global) {
		JSValue table = JS_NewObject(context);
		JS_SetPropertyFunctionList(context, table, FUNCTIONS, static_cast<int>(std::size(FUNCTIONS)));
		JS_FreezeObject(context, table);
		JS_SetPropertyStr(context, global, "Triangle", table);
	}
}

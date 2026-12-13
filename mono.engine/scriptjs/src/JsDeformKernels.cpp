// The `DeformKernels` global, in JavaScript. Half of a pair with
// `scriptluau/src/LuauDeformKernels.cpp`. A stream is an `ArrayBuffer` or a
// typed-array view, so a `Float64Array` is passed as it is.
//
// @tier L10 · shared

#include "JsBindings.hpp"

#include <engine/core/math/Deform.hpp>

#include <cmath>
#include <iterator>
#include <optional>

namespace engine::script {

	namespace {
		namespace dk = core::math::deform;

		JSValueConst Arg(int argc, JSValueConst *argv, int index) {
			return index < argc ? argv[index] : JS_UNDEFINED;
		}

		std::optional<core::math::Bytes> Stream(JSContext *context, JSValueConst value) {
			size_t length = 0;
			if (JS_IsArrayBuffer(value)) {
				uint8_t *data = JS_GetArrayBuffer(context, &length, value);
				if (data == nullptr && length != 0) return std::nullopt;
				return core::math::Bytes(reinterpret_cast<std::byte *>(data), length);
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
			return core::math::Bytes(reinterpret_cast<std::byte *>(base + offset), length);
		}

		bool Number(JSContext *context, JSValueConst value, double &out) {
			if (!JS_IsNumber(value) || JS_ToFloat64(context, &out, value) != 0) {
				JS_ThrowTypeError(context, "expected a number");
				return false;
			}
			return true;
		}

		bool Count(JSContext *context, JSValueConst value, uint32_t &out) {
			double number = 0;
			if (!Number(context, value, number) || !(number >= 0.0) || number > 4294967295.0 ||
				std::floor(number) != number) {
				JS_ThrowTypeError(context, "expected a whole number from 0 to 2^32 - 1");
				return false;
			}
			out = uint32_t(number);
			return true;
		}

#define STREAM(name, index)                                                                                  \
	const std::optional<core::math::Bytes> name = Stream(context, Arg(argc, argv, index));                   \
	if (!name) return JS_EXCEPTION
#define COUNT(name, index)                                                                                   \
	uint32_t name = 0;                                                                                       \
	if (!Count(context, Arg(argc, argv, index), name)) return JS_EXCEPTION
#define NUMBER(name, index)                                                                                  \
	double name = 0;                                                                                         \
	if (!Number(context, Arg(argc, argv, index), name)) return JS_EXCEPTION

		JSValue SolveLinks(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			STREAM(positions, 0);
			STREAM(weights, 1);
			STREAM(links, 2);
			COUNT(count, 3);
			COUNT(iterations, 4);
			return JS_NewBool(context, dk::SolveLinks(*positions, *weights, *links, count, iterations));
		}

		JSValue ShapeMatch(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			STREAM(positions, 0);
			STREAM(pinned, 1);
			STREAM(offsets, 2);
			STREAM(members, 3);
			STREAM(rest, 4);
			COUNT(clusters, 5);
			NUMBER(share, 6);
			return JS_NewBool(
				context, dk::ShapeMatch(*positions, *pinned, *offsets, *members, *rest, clusters, share)
			);
		}

		JSValue DualQuaternionSkin(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			STREAM(out, 0);
			STREAM(rest, 1);
			STREAM(bones, 2);
			COUNT(boneCount, 3);
			STREAM(offsets, 4);
			STREAM(influences, 5);
			COUNT(vertices, 6);
			NUMBER(girth, 7);
			return JS_NewBool(
				context,
				dk::DualQuaternionSkin(*out, *rest, *bones, boneCount, *offsets, *influences, vertices, girth)
			);
		}

#undef STREAM
#undef COUNT
#undef NUMBER

		const JSCFunctionListEntry KERNELS[] = {
			JS_CFUNC_DEF("SolveLinks", 5, SolveLinks),
			JS_CFUNC_DEF("ShapeMatch", 7, ShapeMatch),
			JS_CFUNC_DEF("DualQuaternionSkin", 8, DualQuaternionSkin),
		};
	}

	void InstallJsDeformKernels(JSContext *context, JSValueConst global) {
		JSValue table = JS_NewObject(context);
		JS_SetPropertyFunctionList(context, table, KERNELS, int(std::size(KERNELS)));
		JS_FreezeObject(context, table);
		JS_SetPropertyStr(context, global, "DeformKernels", table);
	}
}

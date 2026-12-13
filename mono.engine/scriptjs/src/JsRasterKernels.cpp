// The `RasterKernels` global, in JavaScript. Half of a pair with
// `scriptluau/src/LuauRasterKernels.cpp`. A stream is an `ArrayBuffer` or a
// typed-array view.
//
// @tier L10 · shared

#include "JsBindings.hpp"

#include <engine/core/math/Raster.hpp>

#include <cmath>
#include <iterator>
#include <optional>

namespace engine::script {

	namespace {
		namespace rk = core::math::raster;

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

		// `{ triangles, triangleCount, cornerVertex, cornerUV, positions }`.
		bool Streams(JSContext *context, JSValueConst value, rk::SurfaceStreams &streams) {
			if (!JS_IsObject(value)) {
				JS_ThrowTypeError(
					context, "expected { triangles, triangleCount, cornerVertex, cornerUV, positions }"
				);
				return false;
			}
			const std::pair<const char *, uint32_t *> fields[] = {
				{"triangles", &streams.Triangles},
				{"triangleCount", &streams.TriangleCount},
				{"cornerVertex", &streams.CornerVertex},
				{"cornerUV", &streams.CornerUV},
				{"positions", &streams.Positions},
			};
			for (const auto &[name, out] : fields) {
				JSValue entry = JS_GetPropertyStr(context, value, name);
				const bool ok = Count(context, entry, *out);
				JS_FreeValue(context, entry);
				if (!ok) return false;
			}
			return true;
		}

#define STREAM(name, index)                                                                                  \
	const std::optional<core::math::Bytes> name = Stream(context, Arg(argc, argv, index));                   \
	if (!name) return JS_EXCEPTION
#define COUNT(name, index)                                                                                   \
	uint32_t name = 0;                                                                                       \
	if (!Count(context, Arg(argc, argv, index), name)) return JS_EXCEPTION

		JSValue Capsules(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			STREAM(pixels, 0);
			COUNT(width, 1);
			COUNT(height, 2);
			COUNT(tile, 3);
			STREAM(mesh, 4);
			rk::SurfaceStreams streams;
			if (!Streams(context, Arg(argc, argv, 5), streams)) return JS_EXCEPTION;
			STREAM(values, 6);
			STREAM(capsules, 7);
			COUNT(count, 8);
			STREAM(kinds, 9);
			double cell = 0;
			if (!Number(context, Arg(argc, argv, 10), cell)) return JS_EXCEPTION;
			const bool channels = JS_ToBool(context, Arg(argc, argv, 11)) == 1;
			const std::optional<bool> touched = rk::Capsules(
				*pixels,
				width,
				height,
				tile,
				*mesh,
				streams,
				*values,
				*capsules,
				count,
				*kinds,
				cell,
				channels
			);
			return touched ? JS_NewBool(context, *touched) : JS_NULL;
		}

#undef STREAM
#undef COUNT

		const JSCFunctionListEntry KERNELS[] = {
			JS_CFUNC_DEF("Capsules", 12, Capsules),
		};
	}

	void InstallJsRasterKernels(JSContext *context, JSValueConst global) {
		JSValue table = JS_NewObject(context);
		JS_SetPropertyFunctionList(context, table, KERNELS, int(std::size(KERNELS)));
		JS_FreezeObject(context, table);
		JS_SetPropertyStr(context, global, "RasterKernels", table);
	}
}

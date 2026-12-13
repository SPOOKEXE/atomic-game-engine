// The `GeometryKernels` global, in JavaScript. Half of a pair with
// `scriptluau/src/LuauGeometryKernels.cpp`. A stream is an `ArrayBuffer` or a
// typed-array view.
//
// @tier L10 · shared

#include "JsBindings.hpp"

#include <engine/core/math/MeshBuffers.hpp>

#include <cmath>
#include <iterator>
#include <optional>

namespace engine::script {

	namespace {
		namespace gk = core::math::mesh;

		// Reads arguments in order; the first bad one leaves an exception pending.
		struct Reader {
			JSContext *Context;
			int Argc;
			JSValueConst *Argv;
			int At = 0;
			bool Failed = false;

			JSValueConst Next() {
				return At < Argc ? Argv[At++] : (At++, JS_UNDEFINED);
			}

			core::math::Bytes Bytes() {
				if (Failed) return {};
				const JSValueConst value = Next();
				size_t length = 0;
				if (JS_IsArrayBuffer(value)) {
					uint8_t *data = JS_GetArrayBuffer(Context, &length, value);
					return {reinterpret_cast<std::byte *>(data), length};
				}
				size_t offset = 0, element = 0;
				JSValue backing = JS_GetTypedArrayBuffer(Context, value, &offset, &length, &element);
				if (JS_IsException(backing)) {
					JS_FreeValue(Context, JS_GetException(Context));
					JS_ThrowTypeError(Context, "expected an ArrayBuffer or a typed array");
					Failed = true;
					return {};
				}
				size_t backingLength = 0;
				uint8_t *base = JS_GetArrayBuffer(Context, &backingLength, backing);
				JS_FreeValue(Context, backing);
				if (base == nullptr || offset + length > backingLength) {
					JS_ThrowTypeError(Context, "expected an ArrayBuffer or a typed array");
					Failed = true;
					return {};
				}
				return {reinterpret_cast<std::byte *>(base + offset), length};
			}

			double Number() {
				if (Failed) return 0;
				double value = 0;
				const JSValueConst arg = Next();
				if (!JS_IsNumber(arg) || JS_ToFloat64(Context, &value, arg) != 0) {
					JS_ThrowTypeError(Context, "expected a number");
					Failed = true;
				}
				return value;
			}

			uint32_t Count() {
				const double value = Number();
				if (!Failed && (!(value >= 0.0) || value > 4294967295.0 || std::floor(value) != value)) {
					JS_ThrowTypeError(Context, "expected a whole number from 0 to 2^32 - 1");
					Failed = true;
				}
				return Failed ? 0 : uint32_t(value);
			}

			bool Flag() {
				const JSValueConst arg = Next();
				return JS_IsBool(arg) && JS_VALUE_GET_BOOL(arg);
			}

			JSValue Answer(bool ok) const {
				return Failed ? JS_EXCEPTION : JS_NewBool(Context, ok);
			}
		};

		JSValue Bands(JSContext *c, JSValueConst, int n, JSValueConst *v) {
			Reader r{c, n, v};
			auto out = r.Bytes();
			auto rings = r.Count(), sides = r.Count();
			auto closed = r.Flag();
			return r.Failed ? JS_EXCEPTION : r.Answer(gk::BandsInto(out, rings, sides, closed));
		}
		JSValue Tube(JSContext *c, JSValueConst, int n, JSValueConst *v) {
			Reader r{c, n, v};
			auto out = r.Bytes();
			auto points = r.Bytes();
			auto count = r.Count();
			auto radius = r.Number(), taper = r.Number();
			auto sides = r.Count();
			auto closed = r.Flag();
			return r.Failed ? JS_EXCEPTION
							: r.Answer(gk::TubeInto(out, points, count, radius, taper, sides, closed));
		}
		JSValue Lathe(JSContext *c, JSValueConst, int n, JSValueConst *v) {
			Reader r{c, n, v};
			auto out = r.Bytes();
			auto profile = r.Bytes();
			auto rows = r.Count(), sides = r.Count();
			auto ox = r.Number(), oy = r.Number(), oz = r.Number();
			return r.Failed ? JS_EXCEPTION : r.Answer(gk::LatheInto(out, profile, rows, sides, ox, oy, oz));
		}
		JSValue Cap(JSContext *c, JSValueConst, int n, JSValueConst *v) {
			Reader r{c, n, v};
			auto out = r.Bytes();
			auto indices = r.Bytes();
			auto points = r.Bytes();
			auto count = r.Count();
			auto height = r.Number();
			auto rings = r.Count();
			auto flip = r.Flag();
			return r.Failed ? JS_EXCEPTION
							: r.Answer(gk::CapInto(out, indices, points, count, height, rings, flip));
		}
		JSValue Stitch(JSContext *c, JSValueConst, int n, JSValueConst *v) {
			Reader r{c, n, v};
			auto out = r.Bytes();
			auto a = r.Bytes();
			auto an = r.Count();
			auto b = r.Bytes();
			auto bn = r.Count(), count = r.Count();
			return r.Failed ? JS_EXCEPTION : r.Answer(gk::StitchInto(out, a, an, b, bn, count));
		}
		JSValue Mirror(JSContext *c, JSValueConst, int n, JSValueConst *v) {
			Reader r{c, n, v};
			auto out = r.Bytes();
			auto indices = r.Bytes();
			auto source = r.Bytes();
			auto vertices = r.Count();
			auto sourceIndices = r.Bytes();
			auto count = r.Count();
			return r.Failed ? JS_EXCEPTION
							: r.Answer(gk::MirrorInto(out, indices, source, vertices, sourceIndices, count));
		}
		JSValue Subdivide(JSContext *c, JSValueConst, int n, JSValueConst *v) {
			Reader r{c, n, v};
			auto out = r.Bytes();
			auto indices = r.Bytes();
			auto source = r.Bytes();
			auto vertices = r.Count();
			auto sourceIndices = r.Bytes();
			auto count = r.Count();
			if (r.Failed) return JS_EXCEPTION;
			const int64_t written = gk::SubdivideInto(out, indices, source, vertices, sourceIndices, count);
			return written < 0 ? JS_FALSE : JS_NewFloat64(c, double(written));
		}
		// [x, y, z, value], or null.
		JSValue NearestOnTriangles(JSContext *c, JSValueConst, int n, JSValueConst *v) {
			Reader r{c, n, v};
			auto triangles = r.Bytes();
			auto count = r.Count();
			auto stride = r.Count();
			auto x = r.Number();
			auto y = r.Number();
			auto z = r.Number();
			auto reach = r.Number();
			if (r.Failed) return JS_EXCEPTION;
			const auto found = core::math::triangles::NearestInRows(triangles, count, stride, x, y, z, reach);
			if (!found) return JS_NULL;
			JSValue out = JS_NewArray(c);
			for (uint32_t k = 0; k < 4; ++k)
				JS_SetPropertyUint32(c, out, k, JS_NewFloat64(c, (*found)[k]));
			return out;
		}
		// A new ArrayBuffer of 11 f64 per kept triangle, or null.
		JSValue FacingTriangles(JSContext *c, JSValueConst, int n, JSValueConst *v) {
			Reader r{c, n, v};
			auto mesh = r.Bytes();
			const JSValueConst table = n > 1 ? v[1] : JS_UNDEFINED;
			if (r.Failed) return JS_EXCEPTION;
			if (!JS_IsObject(table))
				return JS_ThrowTypeError(c, "expected { positions, triangles, triangleCount, groups }");
			core::math::triangles::GroupedMesh streams;
			const std::pair<const char *, uint32_t *> fields[] = {
				{"positions", &streams.Positions},
				{"triangles", &streams.Triangles},
				{"triangleCount", &streams.TriangleCount},
				{"groups", &streams.Groups},
			};
			for (const auto &[name, out] : fields) {
				JSValue entry = JS_GetPropertyStr(c, table, name);
				double number = 0;
				const bool ok = JS_IsNumber(entry) && JS_ToFloat64(c, &number, entry) == 0 && number >= 0 &&
								number <= 4294967295.0 && std::floor(number) == number;
				JS_FreeValue(c, entry);
				if (!ok) return JS_ThrowTypeError(c, "stream offsets must be whole numbers from 0");
				*out = uint32_t(number);
			}
			Reader rest{c, n > 2 ? n - 2 : 0, n > 2 ? v + 2 : v};
			auto selected = rest.Bytes();
			auto values = rest.Bytes();
			auto ox = rest.Number();
			auto oy = rest.Number();
			auto oz = rest.Number();
			auto threshold = rest.Number();
			if (rest.Failed) return JS_EXCEPTION;
			const auto kept =
				core::math::triangles::Facing(mesh, streams, selected, values, ox, oy, oz, threshold);
			if (!kept) return JS_NULL;
			return JS_NewArrayBufferCopy(
				c, reinterpret_cast<const uint8_t *>(kept->data()), kept->size() * 8
			);
		}

		JSValue Merge(JSContext *c, JSValueConst, int n, JSValueConst *v) {
			Reader r{c, n, v};
			auto out = r.Bytes();
			auto indices = r.Bytes();
			auto a = r.Bytes();
			auto av = r.Count();
			auto ai = r.Bytes();
			auto at = r.Count();
			auto b = r.Bytes();
			auto bv = r.Count();
			auto bi = r.Bytes();
			auto bt = r.Count();
			return r.Failed ? JS_EXCEPTION
							: r.Answer(gk::MergeInto(out, indices, a, av, ai, at, b, bv, bi, bt));
		}

		const JSCFunctionListEntry KERNELS[] = {
			JS_CFUNC_DEF("Bands", 4, Bands),
			JS_CFUNC_DEF("Tube", 7, Tube),
			JS_CFUNC_DEF("Lathe", 7, Lathe),
			JS_CFUNC_DEF("Cap", 7, Cap),
			JS_CFUNC_DEF("Stitch", 6, Stitch),
			JS_CFUNC_DEF("Mirror", 6, Mirror),
			JS_CFUNC_DEF("Merge", 10, Merge),
			JS_CFUNC_DEF("Subdivide", 6, Subdivide),
			JS_CFUNC_DEF("NearestOnTriangles", 7, NearestOnTriangles),
			JS_CFUNC_DEF("FacingTriangles", 8, FacingTriangles),
		};
	}

	void InstallJsGeometryKernels(JSContext *context, JSValueConst global) {
		JSValue table = JS_NewObject(context);
		JS_SetPropertyFunctionList(context, table, KERNELS, int(std::size(KERNELS)));
		JS_FreezeObject(context, table);
		JS_SetPropertyStr(context, global, "GeometryKernels", table);
	}
}

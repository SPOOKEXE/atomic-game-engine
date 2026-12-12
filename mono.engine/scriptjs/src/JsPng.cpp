// The `Png` global, in JavaScript.
//
// Half of a pair with `scriptluau/src/LuauPng.cpp`, with the same three pixel
// shapes: bytes (an `ArrayBuffer` or typed-array view in, an `ArrayBuffer`
// out), a flat array of numbers, and rows `rows[y][x] = [r, g, b, a?]`. Where
// Luau returns several values `Decode` and `ToArray` return
// `{Pixels, Width, Height}`. Bytes the codec refuses throw an `Error` with the
// reason.
//
// @tier L10 · shared

#include "JsBindings.hpp"

#include <engine/imagecodec/Image.hpp>

#include <cmath>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace engine::script {

	namespace {
		namespace ic = imagecodec;

		const ic::Limits LIMITS{8192, 8192, size_t(256) << 20, size_t(256) << 20};

		JSValueConst Arg(int argc, JSValueConst *argv, int index) {
			return index < argc ? argv[index] : JS_UNDEFINED;
		}

		std::optional<std::span<const std::byte>> Bytes(JSContext *context, JSValueConst value) {
			size_t length = 0;
			if (JS_IsArrayBuffer(value)) {
				uint8_t *data = JS_GetArrayBuffer(context, &length, value);
				if (data == nullptr && length != 0) return std::nullopt;
				return std::span(reinterpret_cast<const std::byte *>(data), length);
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
			return std::span(reinterpret_cast<const std::byte *>(base + offset), length);
		}

		bool Whole(JSContext *context, JSValueConst value, double low, double high, double &out) {
			if (!JS_IsNumber(value) || JS_ToFloat64(context, &out, value) != 0 || !(out >= low) ||
				out > high || std::floor(out) != out) {
				JS_ThrowTypeError(context, "expected a whole number from %g to %g", low, high);
				return false;
			}
			return true;
		}

		int Level(JSContext *context, JSValueConst value) {
			double level = 6;
			if (JS_IsNumber(value)) JS_ToFloat64(context, &level, value);
			return int(level);
		}

		bool Byte(JSContext *context, JSValueConst value, std::byte &out) {
			double number = 0;
			if (!JS_IsNumber(value) || JS_ToFloat64(context, &number, value) != 0 || !(number >= 0.0) ||
				number > 255.0) {
				JS_ThrowTypeError(context, "expected pixel values from 0 to 255");
				return false;
			}
			out = std::byte(uint8_t(std::lround(number)));
			return true;
		}

		uint32_t Length(JSContext *context, JSValueConst array) {
			JSValue length = JS_GetPropertyStr(context, array, "length");
			uint32_t out = 0;
			JS_ToUint32(context, &out, length);
			JS_FreeValue(context, length);
			return out;
		}

		JSValue Encoded(
			JSContext *context, uint32_t width, uint32_t height, std::span<const std::byte> pixels, int level
		) {
			std::vector<std::byte> encoded;
			std::string failure;
			if (!ic::EncodePng(width, height, pixels, encoded, failure, level, LIMITS))
				return JS_ThrowInternalError(context, "%s", failure.c_str());
			return JS_NewArrayBufferCopy(
				context, reinterpret_cast<const uint8_t *>(encoded.data()), encoded.size()
			);
		}

		bool Decoded(JSContext *context, JSValueConst value, ic::Image &image) {
			const auto bytes = Bytes(context, value);
			if (!bytes) return false;
			std::string failure;
			if (ic::Decode(*bytes, ic::Format::Png, image, failure, LIMITS)) return true;
			JS_ThrowInternalError(context, "%s", failure.c_str());
			return false;
		}

		JSValue Encode(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const auto pixels = Bytes(context, Arg(argc, argv, 0));
			if (!pixels) return JS_EXCEPTION;
			double width = 0, height = 0;
			if (!Whole(context, Arg(argc, argv, 1), 1, 8192, width) ||
				!Whole(context, Arg(argc, argv, 2), 1, 8192, height))
				return JS_EXCEPTION;
			return Encoded(
				context, uint32_t(width), uint32_t(height), *pixels, Level(context, Arg(argc, argv, 3))
			);
		}

		JSValue Image(JSContext *context, const ic::Image &image, JSValue pixels) {
			JSValue out = JS_NewObject(context);
			JS_SetPropertyStr(context, out, "Pixels", pixels);
			JS_SetPropertyStr(context, out, "Width", JS_NewUint32(context, image.Width));
			JS_SetPropertyStr(context, out, "Height", JS_NewUint32(context, image.Height));
			return out;
		}

		JSValue Decode(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			ic::Image image;
			if (!Decoded(context, Arg(argc, argv, 0), image)) return JS_EXCEPTION;
			return Image(
				context,
				image,
				JS_NewArrayBufferCopy(
					context, reinterpret_cast<const uint8_t *>(image.Pixels.data()), image.Pixels.size()
				)
			);
		}

		JSValue FromArray(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const JSValueConst values = Arg(argc, argv, 0);
			if (!JS_IsArray(values)) return JS_ThrowTypeError(context, "expected an array of pixel values");
			double width = 0, height = 0;
			if (!Whole(context, Arg(argc, argv, 1), 1, 8192, width) ||
				!Whole(context, Arg(argc, argv, 2), 1, 8192, height))
				return JS_EXCEPTION;
			const size_t count = size_t(width) * size_t(height) * 4;
			if (Length(context, values) != count)
				return JS_ThrowTypeError(context, "expected width * height * 4 values");
			std::vector<std::byte> pixels(count);
			for (size_t i = 0; i < count; ++i) {
				JSValue value = JS_GetPropertyUint32(context, values, uint32_t(i));
				const bool ok = Byte(context, value, pixels[i]);
				JS_FreeValue(context, value);
				if (!ok) return JS_EXCEPTION;
			}
			return Encoded(
				context, uint32_t(width), uint32_t(height), pixels, Level(context, Arg(argc, argv, 3))
			);
		}

		JSValue ToArray(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			ic::Image image;
			if (!Decoded(context, Arg(argc, argv, 0), image)) return JS_EXCEPTION;
			JSValue values = JS_NewArray(context);
			for (size_t i = 0; i < image.Pixels.size(); ++i)
				JS_SetPropertyUint32(
					context,
					values,
					uint32_t(i),
					JS_NewUint32(context, std::to_integer<uint8_t>(image.Pixels[i]))
				);
			return Image(context, image, values);
		}

		JSValue FromArray2D(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const JSValueConst rows = Arg(argc, argv, 0);
			if (!JS_IsArray(rows)) return JS_ThrowTypeError(context, "expected rows of pixels");
			const uint32_t height = Length(context, rows);
			if (height == 0 || height > 8192) return JS_ThrowTypeError(context, "expected 1 to 8192 rows");
			uint32_t width = 0;
			std::vector<std::byte> pixels;
			for (uint32_t y = 0; y < height; ++y) {
				JSValue row = JS_GetPropertyUint32(context, rows, y);
				const uint32_t length = JS_IsArray(row) ? Length(context, row) : 0;
				if (y == 0) {
					width = length;
					if (width == 0 || width > 8192) {
						JS_FreeValue(context, row);
						return JS_ThrowTypeError(context, "expected 1 to 8192 pixels per row");
					}
					pixels.resize(size_t(width) * height * 4);
				}
				if (length != width) {
					JS_FreeValue(context, row);
					return JS_ThrowTypeError(context, "expected every row as long as the first");
				}
				for (uint32_t x = 0; x < width; ++x) {
					JSValue pixel = JS_GetPropertyUint32(context, row, x);
					bool ok = JS_IsArray(pixel);
					if (!ok) JS_ThrowTypeError(context, "expected each pixel as [r, g, b, a?]");
					for (uint32_t k = 0; ok && k < 4; ++k) {
						JSValue value = JS_GetPropertyUint32(context, pixel, k);
						std::byte &target = pixels[(size_t(y) * width + x) * 4 + k];
						if (k == 3 && JS_IsUndefined(value))
							target = std::byte{255};
						else
							ok = Byte(context, value, target);
						JS_FreeValue(context, value);
					}
					JS_FreeValue(context, pixel);
					if (!ok) {
						JS_FreeValue(context, row);
						return JS_EXCEPTION;
					}
				}
				JS_FreeValue(context, row);
			}
			return Encoded(context, width, height, pixels, Level(context, Arg(argc, argv, 1)));
		}

		JSValue ToArray2D(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			ic::Image image;
			if (!Decoded(context, Arg(argc, argv, 0), image)) return JS_EXCEPTION;
			JSValue rows = JS_NewArray(context);
			for (uint32_t y = 0; y < image.Height; ++y) {
				JSValue row = JS_NewArray(context);
				for (uint32_t x = 0; x < image.Width; ++x) {
					JSValue pixel = JS_NewArray(context);
					for (uint32_t k = 0; k < 4; ++k) {
						const size_t at = (size_t(y) * image.Width + x) * 4 + k;
						JS_SetPropertyUint32(
							context,
							pixel,
							k,
							JS_NewUint32(context, std::to_integer<uint8_t>(image.Pixels[at]))
						);
					}
					JS_SetPropertyUint32(context, row, x, pixel);
				}
				JS_SetPropertyUint32(context, rows, y, row);
			}
			return rows;
		}

		const JSCFunctionListEntry FUNCTIONS[] = {
			JS_CFUNC_DEF("Encode", 4, Encode),
			JS_CFUNC_DEF("Decode", 1, Decode),
			JS_CFUNC_DEF("FromArray", 4, FromArray),
			JS_CFUNC_DEF("ToArray", 1, ToArray),
			JS_CFUNC_DEF("FromArray2D", 2, FromArray2D),
			JS_CFUNC_DEF("ToArray2D", 1, ToArray2D),
		};
	}

	void InstallJsPng(JSContext *context, JSValueConst global) {
		JSValue table = JS_NewObject(context);
		JS_SetPropertyFunctionList(context, table, FUNCTIONS, static_cast<int>(std::size(FUNCTIONS)));
		JS_FreezeObject(context, table);
		JS_SetPropertyStr(context, global, "Png", table);
	}
}

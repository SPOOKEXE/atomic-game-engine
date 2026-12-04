// The `Png` global, in Luau.
//
// Half of a pair with `scriptjs/src/JsPng.cpp`. Pixels are 8-bit straight
// alpha RGBA, top row first, in one of three shapes: a `buffer` of
// width * height * 4 bytes, a flat array of the same numbers, or rows
// `rows[y][x] = {r, g, b, a?}`. The codec is `imagecodec`. A wrong argument
// type raises; bytes the codec refuses return nil and the reason.
//
// @tier L10 · shared

#include "LuauBindings.hpp"

#include <engine/imagecodec/Image.hpp>

#include <cmath>
#include <cstring>
#include <iterator>
#include <lua.h>
#include <lualib.h>
#include <string>
#include <vector>

namespace engine::script {

	namespace {
		namespace ic = imagecodec;

		// Scripts may make far larger images than a texture upload accepts.
		const ic::Limits LIMITS{8192, 8192, size_t(256) << 20, size_t(256) << 20};

		uint32_t Extent(lua_State *state, int index) {
			const double value = luaL_checknumber(state, index);
			if (!(value >= 1.0) || value > 8192.0 || std::floor(value) != value)
				luaL_argerrorL(state, index, "expected a whole number from 1 to 8192");
			return uint32_t(value);
		}

		int Level(lua_State *state, int index) {
			return int(luaL_optinteger(state, index, 6));
		}

		uint8_t Byte(lua_State *state, int index) {
			const double value = lua_tonumber(state, index);
			if (!lua_isnumber(state, index) || !(value >= 0.0) || value > 255.0)
				luaL_errorL(state, "expected pixel values from 0 to 255");
			return uint8_t(std::lround(value));
		}

		int Refuse(lua_State *state, const std::string &failure) {
			lua_pushnil(state);
			lua_pushlstring(state, failure.data(), failure.size());
			return 2;
		}

		int PushEncoded(
			lua_State *state, uint32_t width, uint32_t height, std::span<const std::byte> pixels, int level
		) {
			std::vector<std::byte> encoded;
			std::string failure;
			if (!ic::EncodePng(width, height, pixels, encoded, failure, level, LIMITS))
				return Refuse(state, failure);
			std::memcpy(lua_newbuffer(state, encoded.size()), encoded.data(), encoded.size());
			return 1;
		}

		// Decodes argument 1, or pushes nil and the reason and returns false.
		bool DecodeArgument(lua_State *state, ic::Image &image) {
			size_t length = 0;
			const void *data = luaL_checkbuffer(state, 1, &length);
			std::string failure;
			if (ic::Decode(
					{static_cast<const std::byte *>(data), length}, ic::Format::Png, image, failure, LIMITS
				))
				return true;
			Refuse(state, failure);
			return false;
		}

		int Encode(lua_State *state) {
			size_t length = 0;
			const void *data = luaL_checkbuffer(state, 1, &length);
			return PushEncoded(
				state,
				Extent(state, 2),
				Extent(state, 3),
				{static_cast<const std::byte *>(data), length},
				Level(state, 4)
			);
		}

		int Decode(lua_State *state) {
			ic::Image image;
			if (!DecodeArgument(state, image)) return 2;
			std::memcpy(lua_newbuffer(state, image.Pixels.size()), image.Pixels.data(), image.Pixels.size());
			lua_pushnumber(state, image.Width);
			lua_pushnumber(state, image.Height);
			return 3;
		}

		int FromArray(lua_State *state) {
			luaL_checktype(state, 1, LUA_TTABLE);
			const uint32_t width = Extent(state, 2), height = Extent(state, 3);
			const size_t count = size_t(width) * height * 4;
			if (size_t(lua_objlen(state, 1)) != count)
				luaL_argerrorL(state, 1, "expected width * height * 4 values");
			std::vector<std::byte> pixels(count);
			for (size_t i = 0; i < count; ++i) {
				lua_rawgeti(state, 1, int(i + 1));
				pixels[i] = std::byte(Byte(state, -1));
				lua_pop(state, 1);
			}
			return PushEncoded(state, width, height, pixels, Level(state, 4));
		}

		int ToArray(lua_State *state) {
			ic::Image image;
			if (!DecodeArgument(state, image)) return 2;
			lua_createtable(state, int(image.Pixels.size()), 0);
			for (size_t i = 0; i < image.Pixels.size(); ++i) {
				lua_pushnumber(state, double(std::to_integer<uint8_t>(image.Pixels[i])));
				lua_rawseti(state, -2, int(i + 1));
			}
			lua_pushnumber(state, image.Width);
			lua_pushnumber(state, image.Height);
			return 3;
		}

		// rows[y][x] = {r, g, b, a?}; every row as long as the first.
		int FromArray2D(lua_State *state) {
			luaL_checktype(state, 1, LUA_TTABLE);
			const size_t height = lua_objlen(state, 1);
			if (height == 0 || height > 8192) luaL_argerrorL(state, 1, "expected 1 to 8192 rows");
			lua_rawgeti(state, 1, 1);
			if (!lua_istable(state, -1)) luaL_argerrorL(state, 1, "expected rows of pixels");
			const size_t width = lua_objlen(state, -1);
			lua_pop(state, 1);
			if (width == 0 || width > 8192) luaL_argerrorL(state, 1, "expected 1 to 8192 pixels per row");
			std::vector<std::byte> pixels(width * height * 4);
			for (size_t y = 0; y < height; ++y) {
				lua_rawgeti(state, 1, int(y + 1));
				if (!lua_istable(state, -1) || size_t(lua_objlen(state, -1)) != width)
					luaL_argerrorL(state, 1, "expected every row as long as the first");
				for (size_t x = 0; x < width; ++x) {
					lua_rawgeti(state, -1, int(x + 1));
					if (!lua_istable(state, -1))
						luaL_argerrorL(state, 1, "expected each pixel as {r, g, b, a?}");
					for (int k = 0; k < 4; ++k) {
						lua_rawgeti(state, -1, k + 1);
						const size_t at = (y * width + x) * 4 + k;
						pixels[at] =
							std::byte(k == 3 && lua_isnil(state, -1) ? uint8_t(255) : Byte(state, -1));
						lua_pop(state, 1);
					}
					lua_pop(state, 1);
				}
				lua_pop(state, 1);
			}
			return PushEncoded(state, uint32_t(width), uint32_t(height), pixels, Level(state, 2));
		}

		int ToArray2D(lua_State *state) {
			ic::Image image;
			if (!DecodeArgument(state, image)) return 2;
			lua_createtable(state, int(image.Height), 0);
			for (uint32_t y = 0; y < image.Height; ++y) {
				lua_createtable(state, int(image.Width), 0);
				for (uint32_t x = 0; x < image.Width; ++x) {
					lua_createtable(state, 4, 0);
					for (int k = 0; k < 4; ++k) {
						const size_t at = (size_t(y) * image.Width + x) * 4 + k;
						lua_pushnumber(state, double(std::to_integer<uint8_t>(image.Pixels[at])));
						lua_rawseti(state, -2, k + 1);
					}
					lua_rawseti(state, -2, int(x + 1));
				}
				lua_rawseti(state, -2, int(y + 1));
			}
			return 1;
		}
	}

	void OpenPng(lua_State *state) {
		static const luaL_Reg functions[] = {
			{"Encode", Encode},
			{"Decode", Decode},
			{"FromArray", FromArray},
			{"ToArray", ToArray},
			{"FromArray2D", FromArray2D},
			{"ToArray2D", ToArray2D},
		};
		lua_createtable(state, 0, int(std::size(functions)));
		for (const luaL_Reg &function : functions) {
			lua_pushcfunction(state, function.func, function.name);
			lua_setfield(state, -2, function.name);
		}
		lua_setreadonly(state, -1, 1);
		lua_setglobal(state, "Png");
	}
}

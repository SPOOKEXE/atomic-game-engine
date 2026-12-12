#pragma once

// The bounds-checked little-endian reader both Roblox mesh readers use
// (`RobloxMesh.cpp`, `RobloxUnion.cpp`), and the colour helper they share.

#include <engine/bake/RobloxMesh.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace engine::bake::detail {

	// Little-endian reads over a byte span that cannot pass its end: a read
	// past it sets `Broken` and returns zero, and every count is checked with
	// `Has` before it sizes anything.
	class Cursor {
	  public:
		explicit Cursor(std::span<const uint8_t> bytes, size_t offset) : Bytes(bytes), Offset(offset) {}

		bool Broken = false;

		size_t Position() const {
			return Offset;
		}
		size_t Remaining() const {
			return Broken || Offset > Bytes.size() ? 0 : Bytes.size() - Offset;
		}
		bool Has(uint64_t count, uint64_t size) const {
			return size == 0 || count <= Remaining() / size;
		}
		bool AtEnd() const {
			return !Broken && Offset == Bytes.size();
		}
		void Skip(size_t count) {
			if (Remaining() < count)
				Broken = true;
			else
				Offset += count;
		}
		uint8_t Byte() {
			if (Remaining() < 1) {
				Broken = true;
				return 0;
			}
			return Bytes[Offset++];
		}
		uint16_t Half() {
			const uint32_t low = Byte();
			return static_cast<uint16_t>(low | (static_cast<uint32_t>(Byte()) << 8));
		}
		uint32_t Word() {
			const uint32_t low = Half();
			return low | (static_cast<uint32_t>(Half()) << 16);
		}
		float Real() {
			const uint32_t bits = Word();
			float value = 0.0f;
			std::memcpy(&value, &bits, sizeof value);
			return value;
		}
		core::Vector3 Vector() {
			const float x = Real();
			const float y = Real();
			return {x, y, Real()};
		}
		// Three `uint16`s, each mapping 0..65534 onto -1..1.
		core::Vector3 Quantised() {
			const auto unit = [](uint16_t value) {
				return (static_cast<float>(value) - 32767.0f) / 32767.0f;
			};
			const float x = unit(Half());
			const float y = unit(Half());
			return {x, y, unit(Half())};
		}

	  private:
		std::span<const uint8_t> Bytes;
		size_t Offset = 0;
	};

	// Appends one vertex's 8-bit RGBA colour.
	inline void Colour(RobloxMesh &mesh, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
		mesh.Colours.push_back({r / 255.0f, g / 255.0f, b / 255.0f});
		mesh.Alphas.push_back(a / 255.0f);
	}
}

// The file of a round body's map.
//
// After the numbers come the six faces by name, each as eight planes: the low and the high
// bytes of what the heights and the water differ from what their neighbours foretell, and
// then moisture, flow, way and fold. Neighbours are alike in every one of them, so each packs
// alone, on a worker of its own. The last eight bytes are a sum over all before them.
//
// Anyone may have written the bytes. Every count is checked against what is there before
// memory is asked for it, and a reader never sees a map that was read in part.

#include "PlanetMapFile.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/planets/PlanetMap.hpp>

#include <atomic>
#include <bit>
#include <optional>
#include <zstd.h>

namespace engine::scene {
	uint64_t detail::PlanetMapSum(std::span<const std::byte> bytes) {
		uint64_t sum = 0x8c1f'36d2'0b7a'94e5ull ^ bytes.size();
		const auto stir = [&](uint64_t word) { sum = (std::rotl(sum, 29) ^ word) * 0x9e3779b97f4a7c15ull; };
		size_t at = 0;
		const auto word = [&](size_t count) {
			uint64_t value = 0;
			for (size_t index = 0; index < count; ++index)
				value |= uint64_t(bytes[at + index]) << (8 * index);
			at += count;
			return value;
		};
		while (at + 8 <= bytes.size())
			stir(word(8));
		if (at < bytes.size()) stir(word(bytes.size() - at));
		sum ^= sum >> 32;
		sum *= 0xd6e8feb86659fd93ull;
		return sum ^ (sum >> 32);
	}

	namespace {
		constexpr uint32_t MAGIC = 0x314C5041; // "APL1"
		constexpr uint16_t VERSION = 1;
		constexpr size_t PLANES = 8;
		constexpr int PACK_LEVEL = 9;
		constexpr size_t SUM_BYTES = 8;

		uint16_t Fold(uint16_t difference) {
			return uint16_t(difference << 1) ^ uint16_t(-(difference >> 15));
		}
		uint16_t Unfold(uint16_t folded) {
			return uint16_t(folded >> 1) ^ uint16_t(-(folded & 1));
		}

		// What the cells before one foretell of it: the plane through its three neighbours.
		template <auto Member> uint16_t Foretold(const PlanetCell *cells, size_t side, size_t x, size_t y) {
			const PlanetCell *const at = cells + y * side + x;
			if (y == 0) return x == 0 ? uint16_t(0) : uint16_t(at[-1].*Member);
			const PlanetCell *const over = at - side;
			if (x == 0) return over->*Member;
			return uint16_t(at[-1].*Member + over->*Member - over[-1].*Member);
		}
		// Water is level or none, so it is as the cell before it.
		uint16_t WaterBefore(const PlanetCell *cells, size_t side, size_t x, size_t y) {
			const PlanetCell *const at = cells + y * side + x;
			return x > 0 ? at[-1].Water : y > 0 ? (at - side)->Water : uint16_t(0);
		}

		using Planes = std::array<std::vector<uint8_t>, PLANES>;

		void Split(const PlanetCell *cells, size_t side, Planes &planes) {
			for (std::vector<uint8_t> &plane : planes)
				plane.resize(side * side);
			for (size_t y = 0, at = 0; y < side; ++y)
				for (size_t x = 0; x < side; ++x, ++at) {
					const PlanetCell &cell = cells[at];
					const uint16_t height =
						Fold(uint16_t(cell.Height - Foretold<&PlanetCell::Height>(cells, side, x, y)));
					const uint16_t water = Fold(uint16_t(cell.Water - WaterBefore(cells, side, x, y)));
					planes[0][at] = uint8_t(height), planes[1][at] = uint8_t(height >> 8);
					planes[2][at] = uint8_t(water), planes[3][at] = uint8_t(water >> 8);
					planes[4][at] =
						uint8_t(cell.Moisture - Foretold<&PlanetCell::Moisture>(cells, side, x, y));
					planes[5][at] = cell.Flow, planes[6][at] = cell.Way, planes[7][at] = cell.Fold;
				}
		}
		void Join(const Planes &planes, size_t side, PlanetCell *cells) {
			for (size_t y = 0, at = 0; y < side; ++y)
				for (size_t x = 0; x < side; ++x, ++at) {
					PlanetCell &cell = cells[at];
					const auto height = uint16_t(planes[0][at] | planes[1][at] << 8);
					const auto water = uint16_t(planes[2][at] | planes[3][at] << 8);
					cell.Height = uint16_t(Unfold(height) + Foretold<&PlanetCell::Height>(cells, side, x, y));
					cell.Water = uint16_t(Unfold(water) + WaterBefore(cells, side, x, y));
					cell.Moisture =
						uint8_t(planes[4][at] + Foretold<&PlanetCell::Moisture>(cells, side, x, y));
					cell.Flow = planes[5][at], cell.Way = planes[6][at], cell.Fold = planes[7][at];
				}
		}
	}

	std::vector<std::byte> PlanetMap::Write() const {
		const size_t side = Numbers.Side, count = side * side;
		std::array<Planes, FACES> planes;
		std::array<std::array<std::vector<std::byte>, PLANES>, FACES> packed;
		parallel::Jobs::For(
			FACES,
			1,
			[&](size_t begin, size_t end) {
				for (size_t face = begin; face < end; ++face)
					Split(Held.data() + face * count, side, planes[face]);
			},
			2
		);
		parallel::Jobs::For(
			FACES * PLANES,
			1,
			[&](size_t begin, size_t end) {
				for (size_t index = begin; index < end; ++index) {
					const std::vector<uint8_t> &plane = planes[index / PLANES][index % PLANES];
					std::vector<std::byte> &out = packed[index / PLANES][index % PLANES];
					out.resize(ZSTD_compressBound(count));
					const size_t bytes =
						ZSTD_compress(out.data(), out.size(), plane.data(), count, PACK_LEVEL);
					// Packing into a buffer of the bound's size cannot fail.
					out.resize(ZSTD_isError(bytes) ? 0 : bytes);
				}
			},
			2
		);

		core::ByteWriter writer;
		writer.WriteUInt32(MAGIC);
		writer.WriteUInt16(VERSION);
		writer.WriteUInt32(Numbers.Side);
		writer.WriteUInt32(Numbers.Seed);
		writer.WriteUInt32(Numbers.Plates);
		for (const float value :
			 {Numbers.Radius,
			  Numbers.SeaLevel,
			  Numbers.Temperature,
			  Numbers.LandShare,
			  Numbers.Age,
			  Numbers.Lowest,
			  Numbers.Highest})
			writer.WriteFloat(value);
		writer.WriteBool(Numbers.HasSea);
		for (uint32_t face = 0; face < FACES; ++face) {
			writer.WriteString(FaceName(face));
			for (const std::vector<std::byte> &plane : packed[face])
				writer.WriteUInt32(uint32_t(plane.size()));
		}
		for (const auto &face : packed)
			for (const std::vector<std::byte> &plane : face)
				writer.WriteRaw(plane.data(), plane.size());
		writer.WriteUInt64(detail::PlanetMapSum(writer.Bytes()));
		return writer.TakeBytes();
	}

	std::shared_ptr<const PlanetMap>
	PlanetMap::Read(std::span<const std::byte> bytes, std::string *why, uint32_t widest) {
		const auto refuse = [&](const char *reason) -> std::shared_ptr<const PlanetMap> {
			if (why != nullptr) *why = reason;
			return nullptr;
		};
		core::ByteReader reader(bytes);
		if (reader.ReadUInt32() != MAGIC) return refuse("it is not a planet's map");
		if (reader.ReadUInt16() != VERSION) return refuse("it is of a version this engine does not know");
		if (bytes.size() < SUM_BYTES) return refuse("it is cut short");
		const std::span<const std::byte> summed = bytes.first(bytes.size() - SUM_BYTES);
		core::ByteReader last(bytes.last(SUM_BYTES));
		if (last.ReadUInt64() != detail::PlanetMapSum(summed)) return refuse("it is cut short or damaged");

		PlanetMapAbout about;
		about.Side = reader.ReadUInt32();
		about.Seed = reader.ReadUInt32();
		about.Plates = reader.ReadUInt32();
		for (float *const value :
			 {&about.Radius,
			  &about.SeaLevel,
			  &about.Temperature,
			  &about.LandShare,
			  &about.Age,
			  &about.Lowest,
			  &about.Highest})
			*value = reader.ReadFloat();
		about.HasSea = reader.ReadBool();
		if (reader.Failed() || about.Side < PLANET_MAP_SIDE[0] || about.Side > PLANET_MAP_SIDE[1] ||
			!std::has_single_bit(about.Side))
			return refuse("its size is none a map has");
		if (about.Side > widest) return refuse("it is larger than is taken here");

		const size_t side = about.Side, count = side * side;
		std::array<std::array<std::span<const std::byte>, PLANES>, FACES> packed;
		std::array<std::array<uint32_t, PLANES>, FACES> sizes{};
		std::array<uint32_t, FACES> order{};
		std::array<bool, FACES> named{};
		for (uint32_t &at : order) {
			const std::string_view name = reader.ReadString();
			at = FACES;
			for (uint32_t face = 0; face < FACES; ++face)
				if (name == FaceName(face)) at = face;
			if (reader.Failed() || at == FACES || named[at])
				return refuse("its faces are not those of a cube");
			named[at] = true;
			for (uint32_t &size : sizes[at])
				size = reader.ReadUInt32();
		}
		size_t from = reader.Position();
		for (const uint32_t face : order)
			for (size_t plane = 0; plane < PLANES; ++plane) {
				const size_t size = sizes[face][plane];
				if (reader.Failed() || size > summed.size() - from) return refuse("it is cut short");
				packed[face][plane] = summed.subspan(from, size);
				from += size;
				if (ZSTD_getFrameContentSize(packed[face][plane].data(), size) != count)
					return refuse("a part of it has another size than the map");
			}
		if (from != summed.size()) return refuse("more bytes follow it");

		std::array<Planes, FACES> planes;
		std::atomic<bool> bad = false;
		parallel::Jobs::For(
			FACES * PLANES,
			1,
			[&](size_t begin, size_t end) {
				for (size_t index = begin; index < end; ++index) {
					const std::span<const std::byte> source = packed[index / PLANES][index % PLANES];
					std::vector<uint8_t> &plane = planes[index / PLANES][index % PLANES];
					plane.resize(count);
					if (ZSTD_decompress(plane.data(), count, source.data(), source.size()) != count)
						bad = true;
				}
			},
			2
		);
		if (bad) return refuse("a part of it does not unpack");
		std::vector<PlanetCell> cells(FACES * count);
		parallel::Jobs::For(
			FACES,
			1,
			[&](size_t begin, size_t end) {
				for (size_t face = begin; face < end; ++face)
					Join(planes[face], side, cells.data() + face * count);
			},
			2
		);
		auto map = Make(about, std::move(cells));
		return map != nullptr ? map : refuse("a number in it is out of its range");
	}
}

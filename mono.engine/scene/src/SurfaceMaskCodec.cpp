#include "SurfaceMaskCodec.hpp"

#include "SurfaceMaskGrid.hpp"

#include <engine/core/Bytes.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene::detail {
	namespace {
		// The first byte, so a later layout can be told from this one.
		constexpr uint8_t LAYOUT = 1;
		// The byte before a tile whose cells differ. A tile of one weight is that
		// weight alone, which is never this because no tile is bare.
		constexpr uint8_t MIXED = 0;
		// The largest side a painted part had.
		constexpr float LARGEST_SIDE = 1e6f;

		// Seven bits a byte, low ones first: keys in order are close together.
		void WriteVarying(core::ByteWriter &writer, uint64_t value) {
			while (value >= 0x80) {
				writer.WriteUInt8(static_cast<uint8_t>(value | 0x80));
				value >>= 7;
			}
			writer.WriteUInt8(static_cast<uint8_t>(value));
		}

		uint64_t ReadVarying(core::ByteReader &reader) {
			uint64_t value = 0;
			for (uint32_t shift = 0; shift < 64; shift += 7) {
				const uint8_t byte = reader.ReadUInt8();
				// The tenth byte has room for one bit, and a last byte of nothing is a
				// longer spelling of the same number.
				if ((shift == 63 && byte > 1) || (shift > 0 && byte == 0)) break;
				value |= uint64_t{byte & 0x7Fu} << shift;
				if ((byte & 0x80) == 0) return value;
			}
			reader.Fail();
			return 0;
		}

		bool IsSide(float side) {
			return std::isfinite(side) && side >= 0.0f && side <= LARGEST_SIDE;
		}

		// A mask's name, checked before it is interned: a name is never given back.
		core::Name ReadMaskName(core::ByteReader &reader) {
			const std::string_view text = reader.ReadString();
			if (text.empty() || text.size() > MAXIMUM_MASK_NAME) {
				reader.Fail();
				return {};
			}
			return core::Name(text);
		}

		bool ReadLayer(core::ByteReader &reader, SurfaceMaskLayer &layer, size_t room, MaskForm form) {
			layer.Mask = ReadMaskName(reader);
			layer.Revision = form == MaskForm::Peer ? reader.ReadUInt64() : 0;
			const uint32_t count = reader.ReadUInt32();
			// Every tile has at least a byte of key and one of weight, so a count
			// the bytes cannot hold is refused before memory is asked for.
			if (reader.Failed() || count == 0 || count > room || count > reader.Remaining() / 2) return false;
			layer.Keys.reserve(count);
			layer.Tiles.reserve(count);
			uint64_t key = 0;
			for (uint32_t index = 0; index < count; index++) {
				const uint64_t step = ReadVarying(reader);
				if (index > 0 && (step == 0 || step > ~uint64_t{0} - key)) return false;
				key += step;
				if (reader.Failed() || !IsTileKey(key)) return false;
				MaskTile tile;
				const uint8_t one = reader.ReadUInt8();
				if (one == MIXED) {
					if (!reader.ReadRaw(tile.Weights.data(), tile.Weights.size())) return false;
					// One weight has one spelling, and only a patch has a bare tile.
					if (std::ranges::all_of(
							tile.Weights, [&](uint8_t weight) { return weight == tile.Weights[0]; }
						) &&
						(form != MaskForm::Patch || tile.Weights[0] != 0))
						return false;
				} else {
					tile.Weights.fill(one);
				}
				layer.Keys.push_back(key);
				layer.Tiles.push_back(tile);
			}
			return !reader.Failed();
		}
	}

	bool IsMaskName(const core::Name &mask) {
		return mask.IsValid() && mask.Text().size() <= MAXIMUM_MASK_NAME;
	}

	void WriteSurfaceMasks(core::ByteWriter &writer, const SurfaceMasks &masks, MaskForm form) {
		writer.WriteUInt8(LAYOUT);
		writer.WriteFloat(masks.CellSize);
		writer.WriteFloat(masks.PaintedSize.X);
		writer.WriteFloat(masks.PaintedSize.Y);
		writer.WriteFloat(masks.PaintedSize.Z);
		writer.WriteUInt8(static_cast<uint8_t>(masks.Layers.size()));
		for (const SurfaceMaskLayer &layer : masks.Layers) {
			writer.WriteString(layer.Mask.Text());
			if (form == MaskForm::Peer) writer.WriteUInt64(layer.Revision);
			writer.WriteUInt32(static_cast<uint32_t>(layer.Keys.size()));
			uint64_t before = 0;
			for (size_t index = 0; index < layer.Keys.size(); index++) {
				WriteVarying(writer, layer.Keys[index] - before);
				before = layer.Keys[index];
				const auto &weights = layer.Tiles[index].Weights;
				const bool even =
					std::ranges::all_of(weights, [&](uint8_t weight) { return weight == weights[0]; });
				if (even && weights[0] != MIXED) {
					writer.WriteUInt8(weights[0]);
				} else {
					writer.WriteUInt8(MIXED);
					writer.WriteRaw(weights.data(), weights.size());
				}
			}
		}
	}

	bool ReadSurfaceMasks(core::ByteReader &reader, SurfaceMasks &out, MaskForm form) {
		out = {};
		SurfaceMasks masks;
		if (reader.ReadUInt8() != LAYOUT) return false;
		masks.CellSize = reader.ReadFloat();
		masks.PaintedSize.X = reader.ReadFloat();
		masks.PaintedSize.Y = reader.ReadFloat();
		masks.PaintedSize.Z = reader.ReadFloat();
		const uint8_t layers = reader.ReadUInt8();
		if (reader.Failed() || !(masks.CellSize >= MINIMUM_MASK_CELL_SIZE) ||
			!(masks.CellSize <= MAXIMUM_MASK_CELL_SIZE) || !IsSide(masks.PaintedSize.X) ||
			!IsSide(masks.PaintedSize.Y) || !IsSide(masks.PaintedSize.Z) || layers > MAXIMUM_SURFACE_MASKS)
			return false;
		size_t room = MAXIMUM_MASK_TILES;
		for (uint8_t index = 0; index < layers; index++) {
			SurfaceMaskLayer layer;
			if (!ReadLayer(reader, layer, room, form)) return false;
			if (!masks.Layers.empty() && !(masks.Layers.back().Mask.Text() < layer.Mask.Text())) return false;
			room -= layer.Keys.size();
			masks.Layers.push_back(std::move(layer));
		}
		out = std::move(masks);
		return true;
	}

	void WriteSurfaceMaskRows(core::ByteWriter &writer, const SurfaceMaskTable &table) {
		writer.WriteUInt8(LAYOUT);
		writer.WriteUInt64(table.NextRevision);
		writer.WriteUInt16(static_cast<uint16_t>(table.Rows.size()));
		for (const SurfaceMaskTable::Row &row : table.Rows) {
			writer.WriteString(row.Mask.Text());
			writer.WriteFloat(row.Colour.R);
			writer.WriteFloat(row.Colour.G);
			writer.WriteFloat(row.Colour.B);
		}
	}

	bool ReadSurfaceMaskRows(core::ByteReader &reader, SurfaceMaskTable &out) {
		out = {};
		SurfaceMaskTable table;
		if (reader.ReadUInt8() != LAYOUT) return false;
		table.NextRevision = reader.ReadUInt64();
		const uint16_t rows = reader.ReadUInt16();
		if (reader.Failed() || rows > MAXIMUM_NAMED_MASKS) return false;
		// Zero stands for paint not stored yet, and a count near its end would come round
		// to the revisions it has given out.
		if (table.NextRevision == 0 || table.NextRevision > ~uint64_t{0} / 2) return false;
		for (uint16_t index = 0; index < rows; index++) {
			SurfaceMaskTable::Row row;
			row.Mask = ReadMaskName(reader);
			for (float *channel : {&row.Colour.R, &row.Colour.G, &row.Colour.B}) {
				*channel = reader.ReadFloat();
				if (!(*channel >= 0.0f) || !(*channel <= 1.0f)) return false;
			}
			if (reader.Failed()) return false;
			if (!table.Rows.empty() && !(table.Rows.back().Mask.Text() < row.Mask.Text())) return false;
			table.Rows.push_back(row);
		}
		out = std::move(table);
		return true;
	}
}

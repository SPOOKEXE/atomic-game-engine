// Hostile bytes for painted masks and for the names a world gives them: a file
// and a peer both hand these to the reader. Whatever is accepted has to be what
// a writer makes, byte for byte.

#include "SurfaceMaskCodec.hpp"
#include "SurfaceMaskGrid.hpp"

#include <engine/core/Bytes.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string_view>

namespace {
	using namespace engine::scene;
	using engine::core::ByteReader;
	using engine::core::ByteWriter;

	void Require(bool condition) {
		if (!condition) std::abort();
	}

	// The bytes a reader took, against what the writer makes of the result.
	void RequireSame(std::span<const std::byte> bytes, const ByteReader &reader, const ByteWriter &writer) {
		Require(std::ranges::equal(writer.Bytes(), bytes.first(bytes.size() - reader.Remaining())));
	}

	void CheckPaint(std::span<const std::byte> bytes, detail::MaskForm form) {
		ByteReader reader(bytes);
		SurfaceMasks masks;
		if (!detail::ReadSurfaceMasks(reader, masks, form)) {
			Require(masks.Layers.empty());
			return;
		}
		size_t tiles = 0;
		for (const SurfaceMaskLayer &layer : masks.Layers) {
			Require(layer.Mask.IsValid() && layer.Keys.size() == layer.Tiles.size() && !layer.Keys.empty());
			Require(std::ranges::adjacent_find(layer.Keys, std::greater_equal<>{}) == layer.Keys.end());
			Require(std::ranges::all_of(layer.Keys, detail::IsTileKey));
			tiles += layer.Keys.size();
		}
		Require(masks.Layers.size() <= MAXIMUM_SURFACE_MASKS && tiles <= MAXIMUM_MASK_TILES);
		ByteWriter writer;
		detail::WriteSurfaceMasks(writer, masks, form);
		RequireSame(bytes, reader, writer);
	}

	void CheckRows(std::span<const std::byte> bytes) {
		ByteReader reader(bytes);
		SurfaceMaskTable table;
		if (!detail::ReadSurfaceMaskRows(reader, table)) {
			Require(table.Rows.empty());
			return;
		}
		Require(table.Rows.size() <= MAXIMUM_NAMED_MASKS);
		ByteWriter writer;
		detail::WriteSurfaceMaskRows(writer, table);
		RequireSame(bytes, reader, writer);
	}

	void WriteSeeds(const std::filesystem::path &folder) {
		SurfaceMasks masks;
		MaskTile full, mixed;
		full.Weights.fill(255);
		for (size_t cell = 0; cell < mixed.Weights.size(); cell++)
			mixed.Weights[cell] = static_cast<uint8_t>(cell * 3);
		masks.Layers.push_back(
			{engine::core::Name("Rock"),
			 7,
			 {*detail::TileKey(2, 0, 0, 0), *detail::TileKey(2, 0, 0, 1)},
			 {full, mixed}}
		);
		masks.Layers.push_back(
			{engine::core::Name("Vegetation"), 9, {*detail::TileKey(5, -3, 40, -9)}, {mixed}}
		);
		SurfaceMaskTable table;
		table.Rows = {
			{engine::core::Name("Rock"), {0.5f, 0.5f, 0.5f}}, {engine::core::Name("Vegetation"), {1, 0, 0}}
		};
		const auto write = [&](std::string_view name, uint8_t kind, const ByteWriter &writer) {
			std::ofstream file(folder / name, std::ios::binary);
			file.put(static_cast<char>(kind));
			const std::span<const std::byte> bytes = writer.Bytes();
			file.write(
				reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())
			);
			Require(file.good());
		};
		ByteWriter saved, sent, rows, changed;
		detail::WriteSurfaceMasks(saved, masks, detail::MaskForm::File);
		detail::WriteSurfaceMasks(sent, masks, detail::MaskForm::Peer);
		detail::WriteSurfaceMaskRows(rows, table);
		masks.Layers[0].Tiles[0] = {};
		detail::WriteSurfaceMasks(changed, masks, detail::MaskForm::Patch);
		write("saved", 0, saved);
		write("sent", 1, sent);
		write("rows", 2, rows);
		write("patch", 3, changed);
	}
}

// The first byte picks the reader, so one corpus covers all four.
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	if (size == 0) return 0;
	const std::span<const std::byte> bytes(reinterpret_cast<const std::byte *>(data + 1), size - 1);
	switch (data[0] % 4) {
	case 0:
		CheckPaint(bytes, detail::MaskForm::File);
		break;
	case 1:
		CheckPaint(bytes, detail::MaskForm::Peer);
		break;
	case 2:
		CheckRows(bytes);
		break;
	default:
		CheckPaint(bytes, detail::MaskForm::Patch);
		break;
	}
	return 0;
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	if (*count == 3 && std::string_view((*arguments)[1]) == "--write-seeds") {
		WriteSeeds((*arguments)[2]);
		std::exit(EXIT_SUCCESS);
	}
	return 0;
}

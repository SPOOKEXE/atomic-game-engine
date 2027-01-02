// The readers of other programs' files that are too large to write by hand: FBX,
// Blender and Photoshop, found through the registry as an import finds them.

#include "BlendBytes.hpp"
#include "FbxBytes.hpp"
#include "PsdBytes.hpp"

#include <engine/bake/Importer.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {
	using namespace engine;
	using namespace engine::bake::testing;

	// The registry's row for the bytes, or null for one of the formats this
	// target is not about.
	const bake::Importer *RowOf(std::span<const std::byte> bytes) {
		// The name decides only for a compressed `.blend`, which starts like any
		// other compressed file.
		const bake::Importer *row = bake::ImporterRegistry::BuiltIn().For("seed.blend", bytes);
		if (row == nullptr || (row->Name != "fbx" && row->Name != "blend" && row->Name != "psd"))
			return nullptr;
		return row;
	}

	// @return Whether the file was read.
	bool Check(const bake::Importer &row, std::span<const std::byte> bytes) {
		bake::ImportNote failure;
		if (row.Image) {
			assets::TextureData image;
			const bool read = row.Image(bytes, image, failure);
			Need(read ? image.IsValid() : image.Pixels.empty() && !failure.Reason.empty());
			return read;
		}
		bake::ImportedModel model;
		const bool read = row.Model(bytes, model, failure);
		Need(read ? model.Mesh.IsValid() : model.Mesh.Vertices.empty() && !failure.Reason.empty());
		return read;
	}

	void WriteSeeds(const std::filesystem::path &directory) {
		std::filesystem::create_directories(directory);
		const auto seed = [&](const std::string &name, std::span<const std::byte> bytes) {
			const bake::Importer *row = RowOf(bytes);
			Need(row != nullptr && Check(*row, bytes));
			std::ofstream file(directory / name, std::ios::binary);
			file.write(
				reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())
			);
			Need(file.good());
		};
		seed("house.text.fbx", BytesOf(FBX_HOUSE));
		seed("house.7400.fbx", BinaryHouse(7400, false));
		seed("house.7700.fbx", BinaryHouse(7700, true));
		seed("rigged.fbx", BytesOf(RiggedFbx(3, 2)));
		// A chain as deep as an input may be long, for the small stack the recipe
		// runs with.
		seed("chain.fbx", BytesOf(RiggedFbx(1500, 0)));
		const Rigged rig{3, 2, 5};
		for (const Dialect dialect :
			 {Dialect{279, true, false}, Dialect{279, false, true}, Dialect{306, true, false}})
			seed(
				"rigged." + std::to_string(dialect.Version) + (dialect.Big ? ".big" : "") + ".blend",
				House(dialect, rig)
			);
		seed("house.405.blend", House({405, true, false}));
		seed("house.gzip.blend", Gzip(House({279, true, false})));
		seed("house.zstd.blend", Zstandard(House({279, true, false}, rig)));
		for (const PsdShape &shape :
			 {PsdShape{3, 8, false, false, true, true},
			  PsdShape{3, 8, true, true, false, true},
			  PsdShape{3, 16, true, false, true, true},
			  PsdShape{4, 8, true, false, false, true},
			  PsdShape{3, 32, false, false, false, true}})
			seed(
				"mode" + std::to_string(shape.Mode) + "." + std::to_string(shape.Depth) +
					(shape.Packed ? ".packed" : "") + (shape.Large ? ".large" : "") + ".psd",
				WritePsd(shape, Planes(4))
			);
		seed("indexed.psd", WritePsd({2, 8, false, false, false, true}, Planes(1)));
	}
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	WriteSeeds((*arguments)[2]);
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size) {
	const auto bytes = std::as_bytes(std::span(input, size));
	if (const bake::Importer *row = RowOf(bytes)) (void)Check(*row, bytes);
	return 0;
}

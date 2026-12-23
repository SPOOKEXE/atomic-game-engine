#pragma once

// Turns a block-game resource pack, a folder or a zip, into material sources that `Bake` reads.
//
// A pack names a block's colour `<block>.png` and may lay `<block>_n.png` and `<block>_s.png`
// beside it. Those two follow LabPBR 1.3 (https://shaderlabs.org/wiki/LabPBR_Material_Standard):
//
//   _n  r, g: normal, x to the right and y DOWN. b: ambient occlusion. a: height, 1 at the surface.
//   _s  r: perceptual smoothness. g: reflectance up to 229, a metal from 230.
//       b: porosity up to 64, subsurface scattering above. a: emission up to 254, and 255 for none.
//
// Each block becomes `<block>.mat` with its colour, a normal map with y up, one packed map (red
// roughness, green occlusion, blue metalness, alpha height) and an emission map if it glows.
//
// @tier shared

#include <engine/assets/Texture.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace assetc {
	// The engine's maps for one block. An image with no pixels is one the pack says nothing about.
	struct BlockMaps {
		engine::assets::TextureData Colour;
		engine::assets::TextureData Normal;
		engine::assets::TextureData Packed;
		engine::assets::TextureData Emissive;
		// Mean reflectance of what is not metal over the engine's own 0.04, at most 1.
		float Specular = 1.0f;
		// Means over the block, for a caller that sets them by hand: no map carries them here.
		float Porosity = 0.0f, Scattering = 0.0f;
	};

	// Splits one block's textures. `normal` and `specular` may be empty; one that is a different
	// size from the other is read at the larger size with nearest texels.
	//
	// @param colour RGBA8 pixels, as `engine::bake::ReadImage` gives them.
	BlockMaps ConvertLabPbr(
		const engine::assets::TextureData &colour,
		const engine::assets::TextureData &normal,
		const engine::assets::TextureData &specular
	);

	// One block a pack was read into.
	struct PackBlock {
		// The file stem: `stone`, or `stone_3` for the third tile of a connected texture.
		std::string Name;
		uint32_t Width = 0, Height = 0;
		bool Normal = false, Specular = false, Glows = false;
		// Frames a texture was animated over. Only the first is kept.
		uint32_t Frames = 1;
		float Porosity = 0.0f, Scattering = 0.0f;
	};

	// What `ImportResourcePack` wrote and what it left out.
	struct PackReport {
		std::vector<PackBlock> Blocks;
		// Files that could not be used, each with why.
		std::vector<std::string> Skipped;
	};

	// Reads `pack` and writes one `.mat` and its maps for each block into `output`.
	//
	// Block textures and connected-texture tiles are read, from every namespace in the pack. Item,
	// entity and interface art is not. Files are never written outside `output`, whatever the
	// archive names them.
	//
	// @return `false` with `failure` set when the pack cannot be opened, holds no block, or is over
	//         a limit. Some blocks may be written by then.
	bool ImportResourcePack(
		const std::filesystem::path &pack,
		const std::filesystem::path &output,
		PackReport &report,
		std::string &failure
	);
}

#pragma once

// What a model file gives besides its mesh: the images inside it, the maps its
// materials need in the engine's own layout, and the materials themselves.
//
// The engine has no roughness or metalness number on a material, only maps, so
// a source's factors are multiplied into one packed texture. A map the engine
// reads as it stands is used as it stands.

#include <engine/assets/Material.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/bake/Model.hpp>

#include <assetc/Bake.hpp>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace assetc {

	// An image a model names, wherever it is.
	struct ModelImage {
		bool Found = false;
		// The asset another row already bakes this image to as display colour.
		// Empty for an image inside the model.
		std::string Published;
		// What to name copies after: the image's own source path, or empty for an
		// image inside the model.
		std::string Source;
	};

	// Finds an image by the model's own spelling, and notes why it cannot. The
	// pixels are a second question, because a model that only names a picture
	// must not be cooked again when the picture changes.
	struct ModelImages {
		std::function<ModelImage(const std::string &image, const std::string &material)> Find;
		std::function<
			const engine::assets::TextureData *(const std::string &image, const std::string &material)>
			Pixels;
	};

	struct ModelParts {
		// By published name, so two materials share what they can. Textures are
		// at the size and format the source gave, with no mip chain yet.
		std::map<std::string, engine::assets::TextureData> Textures;
		std::map<std::string, engine::assets::MaterialData> Materials;
	};

	// Converts what the mesh's submeshes use, and renames each submesh's texture
	// to the asset it becomes. A submesh whose image is missing is left plain.
	//
	// @param model  The mesh is changed in place.
	// @param source The model's path relative to the input.
	// @return How many submesh textures were missing.
	size_t ConvertModelParts(
		engine::bake::ImportedModel &model,
		const std::string &source,
		const ModelImages &images,
		ModelParts &out,
		std::vector<Note> &notes
	);
}

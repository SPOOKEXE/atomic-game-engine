#pragma once

// Many placed meshes made into one coarse mesh with one picture, to stand for
// them from far away.
//
// Each piece is reduced, or drawn on three crossed cards when little would be left
// of it, moved into place and copied in, and what it looked like
// is painted into the picture: every triangle, or two that make a parallelogram,
// owns a square of it sized by how large it is in metres. Faces that look the same
// share one, so forty copies of a house cost the picture of one. Tiled textures,
// tints and any number of materials fold into one draw, and no source needs a
// second set of texture coordinates.
//
// @tier L4 · shared

#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace engine::assets {
	// What the alpha of a piece's texture means, as a drawn part's does.
	enum class ProxyAlpha : uint8_t {
		// The piece's own colour shows through it.
		Overlay,
		// It is a hole.
		Cutout,
		// It says where `Surface` tints.
		TintMask,
		// Nothing.
		Ignored,
	};

	// One mesh of the crowd.
	struct ProxyPiece {
		const MeshData *Mesh = nullptr;
		core::CFrame Frame;
		// Multiplies the mesh's own coordinates, about `Middle`.
		core::Vector3 Scale{1.0f, 1.0f, 1.0f};
		// The point of the mesh that lands on `Frame`.
		core::Vector3 Middle;
		// The part's own colour, and what multiplies its texture. Linear.
		std::array<float, 3> Colour{1.0f, 1.0f, 1.0f};
		std::array<float, 3> Surface{1.0f, 1.0f, 1.0f};
		ProxyAlpha Alpha = ProxyAlpha::Overlay;
		// By submesh, or one for a mesh with none. Null, or a list that is too
		// short, is plain colour.
		std::vector<const TextureData *> Textures;
	};

	// How small a proxy has to be, and what may be left out of it.
	struct ProxyOptions {
		// The most triangles of the result. Meshes are reduced alike to fit, or
		// become crossed cards, and then the smallest faces go.
		uint32_t MaximumTriangles = 4096;
		// The longest side of the picture.
		uint32_t MaximumSide = 512;
		// Texels a metre, halved until the picture fits.
		float TexelsPerMetre = 4.0f;
		// Pieces whose whole box is smaller across than this are left out, in
		// metres.
		float SmallestPiece = 0.75f;
	};

	// Many pieces as one mesh with one picture, and what went into it.
	struct ProxyMesh {
		MeshData Mesh;
		TextureData Picture;
		// Whether the picture's alpha is holes, at the usual cutoff of a half.
		bool HasHoles = false;
		uint32_t Pieces = 0;
		uint32_t LeftOut = 0;
		uint32_t SourceTriangles = 0;
	};

	// Builds the one mesh. The result has one submesh whose texture is `texture`.
	// Equal input gives equal bytes.
	//
	// @return False when nothing is left to draw.
	bool BuildProxyMesh(
		std::span<const ProxyPiece> pieces,
		const ProxyOptions &options,
		std::string_view texture,
		ProxyMesh &out
	);
}

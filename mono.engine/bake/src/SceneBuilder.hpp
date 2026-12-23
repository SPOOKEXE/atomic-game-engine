#pragma once

// Turns polygons in many local spaces into one `ImportedModel`.
//
// Shared by the readers whose formats hold polygons with a value per corner:
// FBX and Blender. A reader describes each object as a `ScenePiece`; triangles,
// shared vertices, normals the file left out, material runs, the joint palette
// and morph targets are the same work for both and happen here once.

#include "Importers.hpp"

#include <engine/bake/Model.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine::bake::detail {

	// A column-major affine transform. Double, because a chain of authored
	// parents in centimetres loses millimetres in float.
	struct SceneMatrix {
		std::array<double, 16> Values{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

		double &At(int row, int column) {
			return Values[static_cast<size_t>(column * 4 + row)];
		}
		double At(int row, int column) const {
			return Values[static_cast<size_t>(column * 4 + row)];
		}

		SceneMatrix operator*(const SceneMatrix &other) const;

		std::array<double, 3> Point(double x, double y, double z) const;

		// Twice the signed volume scale. Negative means the transform mirrors.
		double Determinant() const;

		// The affine inverse, or identity when there is none.
		SceneMatrix Inverse() const;

		static SceneMatrix Translation(double x, double y, double z);
		static SceneMatrix Scale(double x, double y, double z);

		// A turn about one axis, 0 to 2, in radians.
		static SceneMatrix Turn(int axis, double radians);
	};

	// One joint of the scene's rigs, in the engine's space.
	struct SceneJoint {
		std::string Name;
		// Position in the builder's joint list, or -1 for a root.
		int32_t Parent = -1;
		SceneMatrix Rest;
	};

	// How strongly one joint holds one control point.
	struct SceneInfluence {
		uint32_t Point = 0;
		uint32_t Joint = 0;
		float Weight = 0.0f;
	};

	// One shape key: offsets in the piece's own space.
	struct SceneMorph {
		std::string Name;
		float DefaultWeight = 0.0f;
		std::vector<uint32_t> Points;
		std::vector<std::array<float, 3>> Offsets;
	};

	// One object's polygons.
	struct ScenePiece {
		// What a report calls it.
		std::string Node;

		// The object's own space to the engine's.
		SceneMatrix Transform;

		std::vector<std::array<float, 3>> Points;

		// Face `f` has corners `[FaceStarts[f], FaceStarts[f + 1])`.
		std::vector<uint32_t> FaceStarts;
		std::vector<uint32_t> CornerPoints;

		// Per corner, or empty when the file held none.
		//@{
		std::vector<std::array<float, 3>> CornerNormals;
		std::vector<std::array<float, 2>> CornerTexCoords;
		//@}

		// What splits a smooth normal when the file held none: edges the author
		// marked, as sorted point pairs, and an angle between faces in radians.
		//@{
		std::vector<std::array<uint32_t, 2>> SharpEdges;
		double SmoothAngle = 4.0;
		//@}

		// Per face, or empty. `FaceFlat` matters only without corner normals.
		// `FaceMaterials` indexes `Materials`.
		//@{
		std::vector<uint8_t> FaceFlat;
		std::vector<uint32_t> FaceMaterials;
		//@}

		// Positions in `ImportedModel::Materials`.
		std::vector<uint32_t> Materials;

		std::vector<SceneInfluence> Influences;
		std::vector<SceneMorph> Morphs;
	};

	// What the objects of one file may state together, whatever a mesh keeps of
	// it: files point at one array from many places.
	inline constexpr uint64_t MAXIMUM_SKIN_WEIGHTS = MAXIMUM_IMPORTED_VERTICES * 8;
	inline constexpr const char *TOO_MANY_SKIN_WEIGHTS = "more skin weights than a mesh can use";

	// Says which object had `extra` shape keys past what a mesh holds. Nothing
	// for none.
	void NoteExtraMorphs(ImportedModel &model, const std::string &node, size_t extra);

	class SceneBuilder {
	  public:
		// Every joint, parents in any order. Call before `Add`.
		std::vector<SceneJoint> Joints;

		// Gives a piece one more shape key. Refuses the file when all of its keys
		// move more points than a mesh holds.
		bool AddMorph(ScenePiece &piece, SceneMorph morph, ImportNote &failure);

		// Adds one object. Refuses a corner past the points, a face past the
		// corners and a count past what a mesh holds, naming the object.
		bool Add(const ScenePiece &piece, ImportNote &failure);

		// Joins the pieces into `model.Mesh`, one run per material in order of
		// first use. `model.Materials` must already be filled.
		bool Finish(ImportedModel &model, ImportNote &failure);

	  private:
		struct Run {
			uint32_t Material = 0;
			std::vector<uint32_t> Indices;
		};
		struct NamedMorph {
			std::string Name;
			float DefaultWeight = 0.0f;
			std::vector<assets::MorphDelta> Deltas;
		};

		Run &RunOf(uint32_t material);

		std::vector<assets::MeshVertex> Vertices;
		std::vector<Run> Runs;
		std::vector<NamedMorph> Morphs;
		// Per output vertex, a span into `Held`.
		std::vector<std::array<uint32_t, 2>> VertexWeights;
		std::vector<SceneInfluence> Held;
		size_t IndexCount = 0;
		uint64_t MorphPoints = 0;
	};

	// One joint's hold on a vertex, in palette slots.
	struct JointWeight {
		uint16_t Joint = 0;
		double Weight = 0.0;
	};

	// Keeps the four heaviest influences, in the order given, and quantises them
	// to sum to 65535. A joint named twice is one influence. A vertex nothing
	// holds keeps four zeros, which every consumer draws unskinned.
	void PackJointWeights(const std::vector<JointWeight> &influences, assets::MeshVertex &vertex);

	// Splits one polygon into triangles of positions in `corners`, keeping its
	// winding. Concave outlines are clipped ear by ear; an outline with no ear, or
	// one past `MAXIMUM_CLIPPED_CORNERS`, falls back to a fan.
	void
	Triangulate(const std::vector<std::array<double, 3>> &corners, std::vector<std::array<uint32_t, 3>> &out);

	// Clipping is quadratic, so one huge face cannot cost more than this square.
	inline constexpr size_t MAXIMUM_CLIPPED_CORNERS = 2048;
}

#pragma once

// Baked mesh data. Runtime code uploads this format; import happens in `bake`.
// @tier L8 · shared

#include <engine/core/Bytes.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace engine::assets {

	// Stable 48-byte vertex-buffer layout.
	struct MeshVertex {
		// Object-space position.
		float Position[3];

		// Object-space normal; need not be unit length.
		float Normal[3];

		// Texture coordinate; importers normalize `v` to image row order.
		float TexCoord[2];

		// Indices into the mesh's joint palette. An unweighted entry is ignored.
		uint16_t Joints[4]{};

		// Normalized unsigned weights. A skinned vertex sums to 65535; an
		// unskinned vertex leaves all four at zero.
		uint16_t Weights[4]{};
	};

	static_assert(sizeof(MeshVertex) == 48);

	// One run of indices drawn with one material.
	struct Submesh {
		// Where this run starts, as an index into `MeshData::Indices`.
		uint32_t FirstIndex = 0;

		// How many indices it covers. Always a multiple of three.
		uint32_t IndexCount = 0;

		// Source material name. Empty selects the default material.
		std::string Material;

		// Published texture asset name. Empty means no texture.
		std::string Texture;

		// The material's flat colour, multiplied into whatever the texture
		// gives - red, green, blue, alpha.
		//
		// **Carried because dropping it loses the model.** Every format this
		// imports from has one: glTF calls it `baseColorFactor` and PMX calls
		// it the diffuse colour, and an untextured model is *nothing but* these
		// - the fox this was built against has ten material runs, no texture at
		// all, and is recognisably a fox only because each run is a different
		// colour. Without this field it would import as a uniformly tinted
		// blob, which looks exactly like a broken importer.
		//
		// White is the identity colour.
		float BaseColour[4] = {1.0f, 1.0f, 1.0f, 1.0f};
	};

	// One joint of the skin a mesh was authored against, in palette order.
	//
	// Carried so a script can rebuild the rig the importer saw without the
	// source file. Scale is not representable, matching `scene::Bone`; an
	// importer moves a joint's scale onto its inverse bind, so `Rest` chain
	// times `InverseBind` still binds the mesh where the file did.
	struct MeshJoint {
		// What the source file called the joint. At most
		// `Mesh::MAXIMUM_MATERIAL_BYTES` bytes.
		std::string Name;

		// The palette slot this joint hangs off, or `NO_PARENT` for a root.
		// Always lower than the joint's own slot, so the list resolves in one
		// forward pass exactly as `scene::Bone::ParentJoint` does.
		uint16_t Parent = 0xFFFFu;

		// Where the joint sits relative to its parent when nothing plays. A
		// root's includes every non-joint node above it in the source scene.
		core::CFrame Rest;

		// Mesh space into joint space at bind time.
		core::CFrame InverseBind;

		// The `Parent` of a root joint.
		static constexpr uint16_t NO_PARENT = 0xFFFFu;
	};

	// How one vertex moves when a morph target is fully on.
	struct MorphDelta {
		// Which entry of `MeshData::Vertices` this moves.
		uint32_t Vertex = 0;

		// Added to the vertex's position, scaled by the target's weight.
		float Position[3] = {};

		// Added to the vertex's normal, scaled by the target's weight. The sum is
		// normalised by whoever deforms.
		float Normal[3] = {};
	};

	// One named shape a mesh can lean toward: a blend shape, a shape key.
	//
	// Sparse, because a face target moves a few hundred vertices of a body that
	// has tens of thousands. Deltas apply before skinning, in mesh space.
	struct MorphTarget {
		// What drives it: a clip curve or a script weight of the same name. At
		// most `Mesh::MAXIMUM_MORPH_NAME_BYTES` bytes, unique in the mesh.
		std::string Name;

		// The weight the mesh rests at when nothing drives the target.
		//
		// **`Vertices` already hold the shape at this weight**, so a mesh nobody
		// drives is drawn right by a reader that ignores targets. A deformer adds
		// each delta `weight - DefaultWeight` times.
		float DefaultWeight = 0.0f;

		// The vertices that move, in strictly increasing `Vertex` order.
		std::vector<MorphDelta> Deltas;
	};

	// A mesh ready to upload.
	struct MeshData {
		// Number of entries the runtime palette must provide. Zero means the
		// mesh is not skinned.
		uint16_t JointCount = 0;

		// The vertices, referenced by `Indices`.
		std::vector<MeshVertex> Vertices;

		// Triangle list, counter-clockwise when viewed from outside.
		std::vector<uint32_t> Indices;

		// The material runs. A mesh with none is drawn whole with the
		// consumer's default.
		std::vector<Submesh> Submeshes;

		// The skin's joints in palette order, or empty when the source carried
		// none. When present there is exactly one per palette slot.
		std::vector<MeshJoint> Skeleton;

		// The shapes a face or a body can lean toward, or empty.
		std::vector<MorphTarget> Morphs;

		// Float4 channels, each empty or one per vertex: four free ones for shaders, and the
		// paint. Upload-only: `Mesh::Write` does not store them, because only a mesh a script
		// builds carries any.
		//
		// The paint is a colour that the surface is multiplied by. A mesh with it is opaque and
		// has no textures of its own, so that a renderer may draw it at once and leave its
		// submeshes to whoever asks for one colour a triangle.
		//@{
		static constexpr size_t SHADER_CHANNELS = 4;
		static constexpr size_t PAINT = SHADER_CHANNELS;
		std::array<std::vector<std::array<float, 4>>, SHADER_CHANNELS + 1> Attributes;
		//@}

		// The object-space bounding box, derived rather than stored.
		//
		// **Nothing on disk says what these are**, and that is the decision
		// worth keeping: a stored bound is a second copy of a fact the vertices
		// already carry, and the copy is the one an attacker gets to choose. A
		// mesh claiming a bound of zero disappears from every frustum test; one
		// claiming a bound of a kilometre is drawn from everywhere. Both are
		// invisible failures that look like renderer bugs. `Read` computes
		// them, so there is one answer and it is the true one.
		//@{
		core::Vector3 Minimum;
		core::Vector3 Maximum;
		//@}

		// Whether this describes a mesh at all.
		//
		// Checks what a consumer would otherwise crash on: a triangle list
		// whose length is not a multiple of three, an index past the end of the
		// vertices, a submesh run reaching past the end of the indices, a morph
		// delta naming a missing vertex, and a non-finite coordinate. It deliberately does not check that
		// normals are unit length or that the submeshes cover every index - both are authoring quality rather
		// than safety, and refusing them would mean refusing real models over something a consumer handles
		// fine.
		//
		// @return `true` when every index and every run is in range and no
		//         coordinate is a NaN or an infinity.
		bool IsValid() const;

		// Recomputes `Minimum` and `Maximum` from the vertices.
		//
		// An empty mesh gets a zero box rather than the inverted one the fold
		// starts from, because an inverted box propagates into a world AABB and
		// makes a containment test answer nonsense.
		void ComputeBounds();
	};

	// Reading and writing the mesh format.
	//
	// Static, for `Texture`'s reason: a mesh has no state.
	//
	// @since v0.9
	class Mesh {
	  public:
		// "AMS1". A file that is not this format has to fail as "not this
		// format" rather than as a plausible count of nine hundred million.
		static constexpr uint32_t MAGIC = 0x31534D41;

		// The version. Bumped when the layout changes, never reused. Version 4
		// appends the morph targets after the skeleton.
		static constexpr uint16_t VERSION = 4;

		// Version 4 with its vertices and indices packed: `WritePacked`.
		static constexpr uint16_t PACKED_VERSION = 5;

		// The coarsest step `WritePacked` puts a position on, a millimetre.
		static constexpr float MAXIMUM_PACKED_STEP = 0.001f;

		// The skeleton without morph targets, still read.
		static constexpr uint16_t SKELETON_VERSION = 3;

		// The skinned vertex format without a skeleton, still read.
		static constexpr uint16_t SKINNED_VERSION = 2;

		// The previous eight-float vertex format, accepted as an unskinned mesh.
		static constexpr uint16_t LEGACY_VERSION = 1;

		// Palettes are bounded so a file cannot request an unbounded GPU buffer.
		static constexpr uint16_t MAXIMUM_JOINTS = 256;

		// The most vertices this will read.
		//
		// A bound on what a corrupt count can make a reader allocate, and the
		// same reasoning `Texture::MAXIMUM_DIMENSION` carries. Four million at
		// 48 bytes each is 192 MB, which is far past any single mesh anybody
		// should publish and far below what would take a machine down before
		// the check ran.
		static constexpr uint32_t MAXIMUM_VERTICES = 4u * 1024u * 1024u;

		// The most indices this will read. Sixteen million is four times the
		// vertex ceiling, which is roughly the ratio a well-shared mesh has.
		static constexpr uint32_t MAXIMUM_INDICES = 16u * 1024u * 1024u;

		// The most material runs this will read. A PMX character uses a few
		// dozen; a thousand is a model that should have been several.
		static constexpr uint32_t MAXIMUM_SUBMESHES = 1024;

		// The furthest from the origin a vertex may sit on any axis. Far past any
		// real model, and small enough that a size, its square and its volume all
		// stay finite in a float.
		static constexpr float MAXIMUM_COORDINATE = 1.0e9f;

		// The longest material or texture name this will read, in bytes.
		static constexpr uint32_t MAXIMUM_MATERIAL_BYTES = 128;

		// The most morph targets one mesh may carry. A face rig built for speech
		// and expression uses fifty to a hundred.
		static constexpr uint32_t MAXIMUM_MORPH_TARGETS = 256;

		// The most deltas over all of a mesh's targets. At 28 bytes each this is
		// 224 MB, past any face and below what a corrupt count could cost.
		static constexpr uint32_t MAXIMUM_MORPH_DELTAS = 8u * 1024u * 1024u;

		// The longest morph target name, in bytes: what a clip's curve name holds,
		// so every target can be driven by a clip.
		static constexpr uint32_t MAXIMUM_MORPH_NAME_BYTES = 64;

		// Whether a header version is one `Read` accepts.
		static constexpr bool Readable(uint16_t version) {
			return version >= LEGACY_VERSION && version <= PACKED_VERSION;
		}

		// Writes a mesh.
		//
		// @param writer Where the bytes go.
		// @param data   The mesh. An invalid one writes nothing.
		// @return `false` when `data` is not a valid mesh or is past a ceiling.
		static bool Write(core::ByteWriter &writer, const MeshData &data);

		// Writes a mesh in about a third of the bytes, for a store or a wire.
		//
		// Positions and texture coordinates land on 65536 steps across the mesh's
		// own box and normals on as many directions a side. Joints, weights,
		// indices and everything after them are exact. A mesh so large that a
		// step would pass `MAXIMUM_PACKED_STEP` is written as `Write` does, so a
		// caller never trades more than that away.
		//
		// @return As `Write`.
		static bool WritePacked(core::ByteWriter &writer, const MeshData &data);

		// Reads a mesh, refusing anything that is not one.
		//
		// Refuses a wrong magic, an unknown version, a count past a ceiling, a
		// count that does not fit in the bytes actually present, an index past
		// the vertices, a submesh run past the indices, an index count that is
		// not a multiple of three, an over-long material name, morph deltas out
		// of order or past the vertices, and any non-finite coordinate. **Every count is checked against what
		// remains before anything is allocated**, which is the difference between a refusal and a
		// decompression bomb.
		//
		// @param reader The bytes to parse.
		// @param out    Filled in on success, left alone otherwise - so a
		//               caller reusing one cannot act on a mixture of the last
		//               good mesh and a bad one.
		// @return `false` on anything malformed. Drop it and count it.
		static bool Read(core::ByteReader &reader, MeshData &out);
	};
}

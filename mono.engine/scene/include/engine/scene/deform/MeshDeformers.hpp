#pragma once

// The authored half of the post-skin deformation stage, drawn by `render`.
//
//   Tension       under a part: measures each vertex's stretch and squash
//                 against its rest shape and writes them to an attribute
//                 channel as (compression, tension, cos 2phi, sin 2phi)
//   WrinkleMesh   under a part: draws the part's mesh split `Subdivision`
//                 times and solves fine folds on it where the coarse surface
//                 is compressed, never under the coarse surface
//   SkinContact   under a part: dents the surface where contactors press it,
//                 spreads the dent over the one-ring, returns the displaced
//                 volume in a rim, springs back, and writes pressure and
//                 memory channels. Its `ColliderGroup` (the shared
//                 `DeformColliderGroup` row) adds the DeformColliders of that
//                 Group in the same model to the part shapes it meets
//   MeshDeformer  under a part: runs a `ComputeService` graph (named by
//                 `Program`, defined in the same world) over the stage's
//                 buffers. Buffers the graph declares by these names are the
//                 stage's own: `Deformed`, `Previous` and `Rest` (F32x4, three
//                 rows a vertex: position, normal, tangent; world space),
//                 `Attributes` (F32x4, four rows a vertex), `Adjacency` (U32,
//                 one-ring starts then neighbours) and `Active` (U32, the
//                 vertex ids, its count the dispatch). They are inputs
//                 (declared External); the graph writes its new shape to
//                 `Result` (as `Deformed`) and channels to `AttributeResult`
//                 (as `Attributes`, or one vec4 a vertex for the one channel
//                 `OutputAttribute` names), which replace the stage's after
//                 it runs.
//
// `MeshPart.ContactField` (a brick resolution, 0 off) makes a mesh part a
// contactor by a narrow-band signed distance brick baked from its triangles,
// rather than by its box.
//
// Every deformer of one part runs in `Order` after the part is skinned, on
// the GPU, and every pass draws the result. `WrinkleMesh` always runs last,
// because it changes which mesh is drawn. A part with no deformer is drawn as
// before and pays nothing. `MeshDeformRow` is what a presenting side copies
// out of a world each frame; it holds no pointer.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/scene/characters/Faces.hpp>
#include <engine/scene/deform/DeviceCloth.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::scene {

	// One component of one of the mesh's four float4 attribute channels,
	// spelled `@attribute1.z` in a property. Channel -1 is none.
	struct AttributeRef {
		int8_t Channel = -1;
		int8_t Component = 0;

		bool IsValid() const {
			return Channel >= 0 && Channel < 4 && Component >= 0 && Component < 4;
		}
		bool operator==(const AttributeRef &) const = default;
	};

	// Reads `@attributeN.c` (N 0 to 3, c one of x y z w) or empty for none.
	std::optional<AttributeRef> ParseAttributeRef(std::string_view text);
	// The spelling `ParseAttributeRef` reads; empty for none.
	std::string FormatAttributeRef(AttributeRef reference);

	// What a `Tension` measures against.
	enum class TensionSource : uint8_t {
		// The rest shape, in frames aligned with the mesh's UV tangent.
		Rest,
		// An attribute channel's xy (a garment's pattern), times `SourceScale`.
		Attribute,
	};

	// The Tension row.
	struct TensionDeformer {
		int32_t Order = 0;
		// The channel written with (compression, tension, cos 2phi, sin 2phi).
		int32_t OutputAttribute = 0;
		// With `Source = Attribute`, the channel whose xy holds rest coordinates.
		int32_t SourceAttribute = 1;
		// Studs per unit of the source attribute.
		float SourceScale = 1.0f;
		// Seconds of low-pass on the output, 0 none.
		float Smoothing = 0.0f;
		// Seconds a compression is held while it fades, 0 none.
		float Memory = 0.0f;
		// A per-vertex rest compression subtracted from the measured one.
		AttributeRef Slack;
		TensionSource Source = TensionSource::Rest;
		bool Enabled = true;
		uint8_t Reserved[4] = {};
	};

	// The WrinkleMesh row.
	struct WrinkleMesh {
		// Midpoint splits of the drawn mesh, 0 to 3.
		int32_t Subdivision = 1;
		// Jacobi sweeps per frame.
		int32_t Iterations = 16;
		// Studs a fine vertex may leave its attachment point; 0 off.
		float Radius = 0.08f;
		// Rest length share the fine edges pull toward; 0.9 buckles past 10% squash.
		float PreStretch = 0.9f;
		// Stiffness of the links across each fine edge, 0 to 1.
		float Bending = 0.3f;
		// Studs between seeded crests; 0 takes 2 pi (FabricStiffness / SubstrateStiffness)^(1/4).
		float Wavelength = 0.0f;
		// Bending stiffness of the fabric and stiffness of what it lies on, for the wavelength.
		float FabricStiffness = 1.0e-4f;
		float SubstrateStiffness = 1.0f;
		// Crest profile exponent: 1 soft knits to 2.5 crisp fabrics.
		float Sharpness = 1.5f;
		float Seed = 0.0f;
		// Scales `Radius` per vertex, where folds may form and how far.
		AttributeRef RadiusAttribute;
		bool Enabled = true;
		uint8_t Reserved[1] = {};
	};

	// The SkinContact row.
	struct SkinContact {
		int32_t Order = 0;
		int32_t Iterations = 12;
		// Studs of depth a fully soft vertex takes before it reports pressure.
		float Softness = 0.5f;
		// Maps the softness attribute to 0..1, floored at MinSoftness.
		float SoftnessScale = 1.0f;
		float MinSoftness = 0.0f;
		// Influence radius per stud of depth.
		float Falloff = 2.5f;
		// Share of the displaced volume returned in the rim, 0 to 1.
		float Bulge = 0.6f;
		// Seconds to spring back to within 1% of a released dent.
		float Recovery = 0.08f;
		// Lowers the spring's damping ratio to 1 - Overshoot.
		float Overshoot = 0.0f;
		// Seconds over which the memory channel fades by e.
		float MemoryTime = 4.0f;
		// Studs apart at rest past which two surfaces of one mesh may meet in SelfContact.
		float SelfContactDistance = 0.5f;
		AttributeRef SoftnessAttribute;
		AttributeRef RegionAttribute;
		AttributeRef PressureAttribute;
		AttributeRef MemoryAttribute;
		bool CollideWithParts = true;
		bool SelfContact = false;
		bool Enabled = true;
		uint8_t Reserved[1] = {};
	};

	// The MeshDeformer row.
	struct MeshDeformer {
		int32_t Order = 0;
		// The one channel the program's `AttributeResult` replaces, or -1 for
		// all four from a four-row result.
		int32_t OutputAttribute = -1;
		bool Enabled = true;
		uint8_t Reserved[7] = {};
		// The `ComputeService:DefineGraph` name of the program.
		core::Name Program;
	};

	// `MeshPart.ContactField`: a brick resolution, 16 to 64, or absent.
	struct ContactField {
		int32_t Resolution = 0;
	};

	// A narrow-band signed distance brick in a part's own (unscaled, rigid)
	// frame, baked once per mesh and Size. Derived, never saved.
	struct ContactFieldBrick {
		uint64_t Key = 0;
		int32_t Resolution = 0;
		// Lowest corner and cell size, in the part's frame.
		core::Vector3 Minimum;
		float Cell = 0.0f;
		// Studs past which samples clamp; inside reads negative.
		float Band = 0.0f;
		std::vector<float> Distances;
	};

	// The shape of a contactor as the stage tests it.
	enum class ContactorShape : uint8_t { Sphere, Capsule, Box, Plane, Field };

	// One thing that presses a SkinContact, in world space.
	struct Contactor {
		uint64_t Source = 0;
		core::CFrame Frame;
		// Box half extents; Radius for a sphere and a capsule; HalfLength along
		// the capsule's Y axis between its sphere centres.
		core::Vector3 HalfExtent{0.5f, 0.5f, 0.5f};
		float Radius = 0.5f;
		float HalfLength = 0.0f;
		// Index into the row set's bricks for a Field.
		uint32_t Brick = 0;
		ContactorShape Shape = ContactorShape::Sphere;
	};

	// What kind of step a deformer is, in stage order.
	enum class DeformStepKind : uint8_t { Tension, SkinContact, Program };

	// One ordered deformer of a part, copied for the presenting side.
	struct DeformStep {
		DeformStepKind Kind = DeformStepKind::Tension;
		uint64_t Source = 0;
		int32_t Order = 0;
		TensionDeformer Tension;
		SkinContact Contact;
		MeshDeformer Program;
		// For a SkinContact, its contactors this frame.
		std::vector<Contactor> Contactors;
	};

	// Every deformer of one drawn part. `Steps` is in run order.
	struct MeshDeformRow {
		// The part's entity id, as `DrawInstance::Source` carries it.
		uint64_t Part = 0;
		std::vector<DeformStep> Steps;
		std::optional<WrinkleMesh> Wrinkle;
		// For a ClothLattice the device solves, where its vertices come from in
		// place of skinning; `Steps` then act on that.
		std::optional<DeviceClothPart> Cloth;
		// The morph weights it shows this frame. They move the mesh before it is
		// skinned, and so before every step.
		std::vector<MorphWeight> Morphs;
		// A script asked for `GetDeformedPositionsAsync` recently.
		bool WantPositions = false;
	};

	// A contact field's brick as a presenting side receives it, by key.
	struct ContactBrickRow {
		uint64_t Key = 0;
		int32_t Resolution = 0;
		core::Vector3 Minimum;
		float Cell = 0.0f;
		float Band = 0.0f;
		std::vector<float> Distances;
	};

	// The deformation rows of one world, in part order.
	struct MeshDeformRows {
		std::vector<MeshDeformRow> Rows;
		std::vector<ContactBrickRow> Bricks;
	};

	// Copies every enabled deformer row of the world, with each SkinContact's
	// contactors gathered and every contact field baked (once per mesh and
	// Size). Parts with no enabled deformer are left out,
	// but for a ClothLattice the device solves and a part with morph weights. The
	// latter stays while its weights are all zero: a deformed mesh's normals come
	// from its shape, and going back and forth would flicker.
	void CollectMeshDeformers(ecs::Store &store, MeshDeformRows &out);

	// Every contactor of `contact` (a SkinContact entity) this frame, sorted by
	// source entity: part shapes near its part when `CollideWithParts`, contact
	// fields in place of their box, and the enabled DeformColliders of its
	// `ColliderGroup` in the same model. Bricks a field needs are appended to
	// `bricks` once.
	void GatherContactors(
		ecs::Store &store,
		ecs::Entity contact,
		std::vector<Contactor> &out,
		std::vector<ContactBrickRow> &bricks
	);

	// Bakes or reuses `part`'s brick. False for a part with no field or no
	// geometry here.
	const ContactFieldBrick *ContactFieldBrickOf(ecs::Store &store, ecs::Entity part);

	// A script's request for this part's deformed positions, and what the
	// presenting side last read back.
	struct DeformReadback {
		// World seconds of the last request; readback stops after a quiet while.
		double RequestedAt = -1.0;
		// World seconds the positions were read back, or negative for none.
		double ReadAt = -1.0;
		// World-space positions, one per drawn vertex.
		std::vector<core::Vector3> Positions;
		// The four attribute channels, sixteen floats a drawn vertex.
		std::vector<float> Attributes;
	};

	// One contact as `SkinContact:GetContacts()` reports it.
	struct ContactReport {
		uint64_t Contactor = 0;
		core::Vector3 Point;
		// From the skin toward the contactor.
		core::Vector3 Normal;
		float Depth = 0.0f;
		float Pressure = 0.0f;
	};

	// What the presenting side last read back for a SkinContact.
	struct SkinContactState {
		double ReadAt = -1.0;
		std::vector<ContactReport> Contacts;
		// Contactors in touch at the last report, sorted.
		std::vector<uint64_t> Touching;
	};

	// A contactor that began touching a SkinContact, for its `Touched` signal.
	struct SkinContactTouch {
		uint64_t Sequence = 0;
		ecs::Entity Contact;
		ecs::Entity Contactor;
	};

	// Resource: the touches reported since the world started, the most recent
	// `CAPACITY`, each numbered so every script runtime reads each once.
	struct SkinContactLog {
		static constexpr size_t CAPACITY = 256;
		uint64_t NextSequence = 1;
		std::vector<SkinContactTouch> Records;
	};

	// Appends a touch to the world's log.
	void LogSkinContactTouch(ecs::Store &store, ecs::Entity contact, ecs::Entity contactor);

	// A part's mesh after its deformers, in drawn vertex order.
	struct DeformedMesh {
		std::vector<core::Vector3> Positions;
		// The four attribute channels, sixteen floats a vertex.
		std::vector<float> Attributes;
		// Per SkinContact (by entity id), what it touches.
		std::vector<std::pair<uint64_t, std::vector<ContactReport>>> Contacts;
	};

	// Evaluates `part`'s deformers on the CPU from its pose as it stands, with
	// no history (springs settled, filters primed): what
	// `MeshPart:GetDeformedPositionsAsync()` returns where nothing draws.
	// Program steps are left out; they run only on a GPU.
	bool EvaluateDeformedMesh(ecs::Store &store, ecs::Entity part, DeformedMesh &out);

	ecs::ClassId TensionClass();
	ecs::ClassId WrinkleMeshClass();
	ecs::ClassId SkinContactClass();
	ecs::ClassId MeshDeformerClass();

	void RegisterMeshDeformerComponents();
	void RegisterMeshDeformerClasses(ecs::ClassId instance);
	// The `ContactField` property, declared on `MeshPart`.
	void RegisterContactFieldProperty(ecs::ClassId meshPart);
}

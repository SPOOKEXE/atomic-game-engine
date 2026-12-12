#pragma once

// Fixed-barrier materialization of canonical regional artifacts.
// @tier L9 · shared
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>
#include <engine/script/ProceduralJobs.hpp>

#include <span>
#include <string>
#include <vector>

namespace engine::script {
	// Stable object identity and its canonical aggregate triangle-index run.
	// These ranges describe ECS geometry, before any presentation repacking.
	struct ProceduralObjectRange {
		std::string Id{};		 // Stable artifact placement or road identity.
		std::string Kind{};		 // Named geometry kind from the shared pure builder.
		uint32_t FirstIndex = 0; // First aggregate triangle-list index.
		uint32_t IndexCount = 0; // Complete triangle-list run length.
		uint16_t Material = 0;	 // Artifact material choice.
		uint16_t Variant = 0;	 // Artifact variant choice.
	};
	// How one publication's identity table differs from the previous one, matched by Id.
	struct ProceduralObjectChanges {
		uint32_t Kept = 0;	  // Same Id, Kind, Material, Variant and index count.
		uint32_t Changed = 0; // Same Id with a different kind, choice or geometry size.
		uint32_t Added = 0;	  // Id absent from the previous table.
		uint32_t Removed = 0; // Previous Id absent from the new table.
	};
	// Derived regional view on the EditableMesh row. Cleared when loaded.
	// Scope fences the mesh to one region: a mesh showing one region refuses
	// another region's publication. Scope, ArtifactDigest and MeshRevision
	// together let a republication of the same canonical artifact skip decoding
	// and the mesh edit; baked installs always restage. Objects is the identity table the next publication
	// diffs against.
	struct ProceduralSceneRegion {
		procedural::RegionScope Scope{};			  // Region owned by this materialization.
		procedural::Digest ArtifactDigest{};		  // Exact canonical artifact backing this view.
		std::vector<ProceduralObjectRange> Objects{}; // Stable identity table in aggregate order, unique Ids.
		uint32_t MeshRevision = 0;					  // EditableMesh revision this view committed.
		ProceduralObjectChanges Changes{};			  // Last publication against the previous table.
	};
	// Matches two identity tables by Id. Both tables must hold unique Ids.
	ProceduralObjectChanges CompareProceduralObjects(
		std::span<const ProceduralObjectRange> previous, std::span<const ProceduralObjectRange> next
	);
	// Owner-local binding captured before generation or baked content admission.
	// Never serialized or sent
	// between worlds. Any intervening target edit refuses publication.
	struct ProceduralSceneTarget {
		procedural::RegionScope Scope{}; // Region owned by this materialization.
		ecs::Entity Mesh{};				 // Full generation-bearing EditableMesh handle.
		ecs::Entity Part{};				 // Full generation-bearing static MeshPart handle.
		uint64_t StoreIdentity = 0;		 // Exact owner-world incarnation fence.
		uint32_t MeshRevision = 0;		 // Geometry revision observed before generation.
		core::Name BeforeFitted{};		 // Expected fitted binding at publication.
		spatial::LayerMask BeforeMask{}; // Expected contact filter at publication.
		core::Name Content{};			 // Existing Mesh and Fitted content binding.
		core::CFrame Frame{};			 // Captured transform; intervening edits refuse publication.
		core::CFrame Previous{};		 // Captured interpolation history.
		core::Vector3 HalfExtent{};		 // Captured display bounds.
	};
	// Called by RegisterProceduralComponents before the component registry seals.
	void RegisterProceduralSceneComponents();
	// Reads and validates a target before admission, without adding components or
	// normalizing any part field. The snapshot fences later target provisioning.
	bool CaptureProceduralSceneTarget(
		const ecs::Store &store,
		procedural::RegionScope scope,
		ecs::Entity mesh,
		ecs::Entity part,
		ProceduralSceneTarget &out,
		procedural::Diagnostic &diagnostic
	);

	// Requires a static MeshPart naming the mesh. Establishes Fitted and the
	// derived component before work starts. Aggregate output is visual-only:
	// the author disables CanCollide and CanQuery first. Binding normalizes the
	// collider mask to empty before generation, so no aggregate trigger box remains.
	// Component addition inherits Store::Set exception guarantees; all part scalar
	// writes follow successful staging and preserve existing geometry on refusal.
	bool BindProceduralSceneTarget(
		ecs::Store &store,
		procedural::RegionScope scope,
		ecs::Entity mesh,
		ecs::Entity part,
		ProceduralSceneTarget &out,
		procedural::Diagnostic &diagnostic
	);
	// Recreates visible geometry from accepted canonical RGA1 artifacts without
	// compiling recipes or running GenerateRegion. All targets publish together.
	// Ordinary baked .amesh assets use the separate asset loading path.
	bool MaterializePublishedProceduralRegions(
		ecs::Store &store, std::span<const ProceduralSceneTarget> targets, procedural::Diagnostic &diagnostic
	);
}

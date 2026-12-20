#pragma once

// The `ClothLattice`, `ClothGroup`, `ClothStrand`, `SoftBody`, `MeshSoftBody`
// and `MeshCloth` instance methods (a `body:` method takes any of the last
// three). Columns, rows and vertices count from 0, like the `Column` and `Row`
// properties of a `ClothAnchor`. Pushing, placing, pinning, mending and resetting change only
// this side's simulation: cloth and soft bodies are simulated on each side
// and never replicated.
namespace engine::script {
	class ScriptCall;

	// `lattice:GetParticles()` -> { Vector3 }, row by row from row 0, or an
	// empty array before its group has stepped. `strand:GetParticles()` is
	// its points in the world from the held end, as simulated.
	void ClothGetParticles(ScriptCall &call);

	// `strand:SetPoints({ Vector3 })`: the strand's points in its parent's
	// frame, from the held end, at most 64. Rebuilds it on its next step.
	void StrandSetPoints(ScriptCall &call);

	// `strand:GetPoints()` -> { Vector3 }, as SetPoints gave them.
	void StrandGetPoints(ScriptCall &call);
	// `lattice:GetParticleUVs()` -> { Vector3 }, each particle's texture
	// coordinate as (U, V, 0) in GetParticles' order, as the lattice is drawn
	// with its UVMode; empty before its first step.
	void ClothGetParticleUVs(ScriptCall &call);

	// `lattice:GetParticle(column, row)` -> Vector3?
	void ClothGetParticle(ScriptCall &call);

	// `lattice:PushParticle(column, row, velocity)` -> boolean
	void ClothPushParticle(ScriptCall &call);

	// `lattice:PlaceParticle(column, row, position)` -> boolean
	void ClothPlaceParticle(ScriptCall &call);

	// `body:GetDeformedVertices()` -> { Vector3 }, one per Mesh vertex in the
	// Mesh's order, or empty before the body has stepped.
	void SoftBodyGetDeformedVertices(ScriptCall &call);

	// `body:GetDisplacements()` -> { number }, how far each Mesh vertex has
	// given way.
	void SoftBodyGetDisplacements(ScriptCall &call);

	// `body:Poke(point, radius, velocity)` -> number of particles moved
	void SoftBodyPoke(ScriptCall &call);

	// `lattice:GetParticleVelocity(column, row)` -> Vector3?, units per second
	void ClothGetParticleVelocity(ScriptCall &call);

	// `lattice:FindNearestParticle(point)` -> { Column, Row, Distance }?
	void ClothFindNearestParticle(ScriptCall &call);

	// `lattice:PinParticle(column, row, pinned?)` -> boolean; pinned defaults
	// to true. A pinned particle stays put until unpinned or the group
	// rebuilds; PlaceParticle drags it.
	void ClothPinParticle(ScriptCall &call);

	// `body:FindNearestVertex(point)` -> { Vertex, Distance }?
	void SoftBodyFindNearestVertex(ScriptCall &call);

	// `body:GetVertexVelocity(vertex)` -> Vector3?, units per second
	void SoftBodyGetVertexVelocity(ScriptCall &call);

	// `body:PlaceVertex(vertex, position)` -> boolean
	void SoftBodyPlaceVertex(ScriptCall &call);

	// `body:PinVertex(vertex, pinned?)` -> boolean; pinned defaults to true
	void SoftBodyPinVertex(ScriptCall &call);

	// `body:GetVolumeRatio()` -> number?, volume now over volume at rest
	void SoftBodyGetVolumeRatio(ScriptCall &call);

	// `tissue:GetLatticeNodes(region)` -> {Vector3}, a lattice region's nodes
	// at rest in its region's frame (region counts from 0).
	void TissueGetLatticeNodes(ScriptCall &call);

	// `tissue:SetRestOffsets(region, direction, offsets)` -> boolean, one
	// offset per node for gravity along direction.
	void TissueSetRestOffsets(ScriptCall &call);

	// `lattice:GetTornCount()`, `strand:GetTornCount()` or
	// `body:GetTornCount()` -> number of torn links, segments or edges
	void DeformGetTornCount(ScriptCall &call);

	// `lattice:Mend()` or `body:Mend()` -> number rejoined. A lattice
	// rejoins the torn cell sides inside it that may hold: it skips any now
	// longer than its rest times the TearStretch its group tears by (a
	// scrap fallen away stays torn, as the next step would tear it again)
	// and any to a particle DropPiece took out; the pieces are found again
	// and the scraps it rejoins tethered as before they tore.
	void DeformMend(ScriptCall &call);

	// `group:GetPieces()` -> { { Id: number, Held: boolean, Particles:
	// number, Stretch: number } } by ascending Id, or empty before the group
	// has stepped. A piece is the particles whole Stretch and Seam links
	// still join, across seams too; its Id is its lowest particle counted
	// over the group, valid until the next step that tears or the next Mend.
	// Held: an anchor or PinParticle holds one of them. Stretch: its largest
	// particle's, as GetStretch reads it.
	void ClothGetPieces(ScriptCall &call);

	// `lattice:GetParticlePieces()` -> { number }, each particle's piece Id
	// (as GetPieces names it) in GetParticles' order, -1 for one DropPiece
	// took out, or empty before its group has stepped.
	void ClothGetParticlePieces(ScriptCall &call);

	// `group:DropPiece(id: number)` -> boolean: takes the free piece `id`
	// (as GetPieces names it) out of the cloth until the group is rebuilt.
	// Its particles stay frozen where they are, draw nothing, meet nothing
	// and are in no piece. False for an id GetPieces does not list (one
	// already dropped, or not a whole number) and for a held piece. A step
	// that tears drops each free particle it leaves alone by itself.
	void ClothDropPiece(ScriptCall &call);

	// `lattice:GetStretch()` -> { number }, in GetParticles' order, each
	// particle's most stretched whole link over its rest length times the
	// TearStretch the group tears by, so 1 tears as the step ends; over its
	// rest length alone when the group does not tear. 0 for a particle no
	// whole link holds; empty before its group has stepped.
	void ClothGetStretch(ScriptCall &call);

	// `group:Reset()`, `lattice:Reset()` (its whole group), `strand:Reset()`
	// (every strand of its parent) or `body:Reset()` -> boolean: rebuilt from
	// the authored shape on the next step.
	void DeformReset(ScriptCall &call);
}

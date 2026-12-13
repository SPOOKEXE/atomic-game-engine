#pragma once

// The `MeshTracker` methods, and what a `MeshPart` answers about its mesh as it
// stands, posed and deformed. Vertex and triangle indices count from 0, like
// the index stream. The `Track*` methods create a child the way `Instance.new`
// would on this side, so a client tracker's children are local.
namespace engine::script {
	class ScriptCall;

	// `tracker:TrackVertex(vertex)` -> TrackedVertex
	void TrackerTrackVertex(ScriptCall &call);

	// `tracker:TrackTriangle(triangle, weights?, normalOffset?)` -> TrackedTriangle
	void TrackerTrackTriangle(ScriptCall &call);

	// `tracker:TrackClosest(point)` -> TrackedTriangle?, the surface point of
	// the mesh as it stands nearest `point`
	void TrackerTrackClosest(ScriptCall &call);

	// `tracker:TrackSurface(count, seed?)` -> { TrackedTriangle }: points spread
	// over the mesh by area, the same for the same mesh and seed. They ride
	// the mesh as it moves, poses or deforms (a ClothLattice or SoftBody is a
	// mesh too, where it is drawn).
	void TrackerTrackSurface(ScriptCall &call);

	// `part:RaycastMesh(origin, direction, limit?)` ->
	// { Triangle, A, B, C, Distance, Position, Normal, U, V, Color }?
	void MeshRaycast(ScriptCall &call);

	// `part:GetVertexPosition(vertex)` -> Vector3?: one vertex where the
	// mesh stands now, without making a TrackedVertex
	void MeshGetVertexPosition(ScriptCall &call);

	// `part:GetVertexPositions()` -> { Vector3 }: every vertex where the
	// mesh stands now, in index order, or empty when the mesh is gone
	void MeshGetVertexPositions(ScriptCall &call);

	// `part:GetTriangleVertices(triangle)` -> { number }?: the triangle's
	// three vertex indices
	void MeshGetTriangleVertices(ScriptCall &call);
}

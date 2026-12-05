#pragma once

// The post-skin deformation stage's instance methods. A client with a
// renderer answers from what its GPU stage last read back (a few frames old)
// and keeps the readback going while a script keeps asking; a host with no
// renderer answers from `scene::EvaluateDeformedMesh`, the stage's CPU
// reference run once with no history.
namespace engine::script {
	class ScriptCall;

	// `part:GetDeformedPositionsAsync()` -> { Vector3 }, world space, one per
	// drawn vertex (a WrinkleMesh's split mesh when it has one).
	void MeshDeformGetPositions(ScriptCall &call);

	// `part:GetDeformedAttributesAsync(channel)` -> { number }, four per drawn
	// vertex: the channel as the surface shader reads it after the deformers.
	void MeshDeformGetAttributes(ScriptCall &call);

	// `part:GetDeformedReadTime()` -> number: the world seconds the values the
	// two calls above return were drawn at, or -1 while they are the CPU
	// evaluation. Readback lags the draw by a few frames. Asking keeps the
	// readback going without building an array.
	void MeshDeformGetReadTime(ScriptCall &call);

	// `contact:GetContacts()` -> { { Contactor: string, Point: Vector3,
	// Normal: Vector3, Depth: number, Pressure: number } }, one per contactor in
	// touch; Contactor is its name and Normal points from the skin toward it.
	void SkinContactGetContacts(ScriptCall &call);

	// `contact:GetContactors()` -> { Instance }, the instances `GetContacts`
	// describes, in the same order.
	void SkinContactGetContactors(ScriptCall &call);
}

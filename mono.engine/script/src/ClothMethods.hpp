#pragma once

// The `ClothLattice` instance methods. Columns and rows count from 0, like
// the `Column` and `Row` properties of a `ClothAnchor`. Pushing and placing
// change only this side's simulation: cloth is simulated on each side and
// never replicated.
namespace engine::script {
	class ScriptCall;

	// `lattice:GetParticles()` -> { Vector3 }, row by row from row 0, or an
	// empty array before its group has stepped.
	void ClothGetParticles(ScriptCall &call);

	// `lattice:GetParticle(column, row)` -> Vector3?
	void ClothGetParticle(ScriptCall &call);

	// `lattice:PushParticle(column, row, velocity)` -> boolean
	void ClothPushParticle(ScriptCall &call);

	// `lattice:PlaceParticle(column, row, position)` -> boolean
	void ClothPlaceParticle(ScriptCall &call);
}

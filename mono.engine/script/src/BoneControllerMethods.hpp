#pragma once

// The IK bone controller instance methods, shared by
// `IKHierarchyBoneController` and `IKCustomBoneController`.
namespace engine::script {
	class ScriptCall;

	// `controller:Solve()` -> boolean: solve now, AutoTick or not.
	void BoneControllerSolve(ScriptCall &call);

	// `controller:GetChain()` -> { Bone }, root first.
	void BoneControllerGetChain(ScriptCall &call);

	// `controller:SetChain(bones)` -> boolean (custom controllers only).
	void BoneControllerSetChain(ScriptCall &call);

	// `controller:AddBone(bone)` -> boolean (custom controllers only).
	void BoneControllerAddBone(ScriptCall &call);

	// `controller:ClearChain()` (custom controllers only).
	void BoneControllerClearChain(ScriptCall &call);

	// `controller:GetBoneInterpolations(alpha?)` ->
	// { { Index, Previous, Current, Interpolated? } } from the last solve, Index
	// being the bone's place in `GetChain()`.
	void BoneControllerGetBoneInterpolations(ScriptCall &call);

	// `controller:GetTargetError()` -> number?: how far the chain's tip ended
	// from Target after the last solve, nil before one. At or under
	// Tolerance means the target was reached.
	void BoneControllerGetTargetError(ScriptCall &call);
}

#pragma once

// Methods for motion matching, retargeting, compression and faces.
//
// `MotionDatabase`
//   BuildLocomotion(rig?, maximumError?)  the built-in walking, moved onto a rig
//   BuildFromClips(rig, options?)         from its own Animation children
//   GetClips()                            what was baked
//   GetLocomotionRig()                    the built-in walking's own joints
// `Animator`
//   LoadMotionMatcher(database)           a MotionMatcher track, as LoadAnimation
// `MotionMatcher`
//   GetMatchInfo()                        what the last search did
// `RetargetProfile`
//   MatchRigs(source, target)             pairs bones by name
//   SetBone(source, target?, adjust?)     pairs one by hand, or unpairs it
//   GetBones()
//   RetargetClip(animation, parent?)      a new Animation for the target rig
// `AnimationBuffer`
//   CompressClip(rig, maximumError?)      in place; returns the error measured
// A part
//   SetMorphWeight(target, weight?), GetMorphWeight(target), GetMorphTargets()
// `EditableMesh`
//   SetMorphTarget(name, vertices, positions, normals?)
// `FaceController`
//   SayLine(cues, duration?), IsSpeaking(), SetPose(name, weights?), GetPose(name),
//   GetPoses()
//
// Building raises with the reason, naming the clip or bone at fault: content
// that did not bake is a mistake in the script, not a state to branch on.
namespace engine::script {
	class ScriptCall;

	void MotionDatabaseBuildLocomotion(ScriptCall &call);
	void MotionDatabaseBuild(ScriptCall &call);
	void MotionDatabaseGetClips(ScriptCall &call);
	void MotionDatabaseGetLocomotionRig(ScriptCall &call);
	void AnimatorLoadMotionMatcher(ScriptCall &call);
	void MotionMatcherGetMatchInfo(ScriptCall &call);
	void RetargetProfileMatchRigs(ScriptCall &call);
	void RetargetProfileSetBone(ScriptCall &call);
	void RetargetProfileGetBones(ScriptCall &call);
	void RetargetProfileRetarget(ScriptCall &call);
	void AnimationBufferCompress(ScriptCall &call);
	void MorphSetWeight(ScriptCall &call);
	void MorphGetWeight(ScriptCall &call);
	void MorphGetTargets(ScriptCall &call);
	void MorphSetTarget(ScriptCall &call);
	void FaceSay(ScriptCall &call);
	void FaceIsSpeaking(ScriptCall &call);
	void FaceSetPose(ScriptCall &call);
	void FaceGetPose(ScriptCall &call);
	void FaceGetPoses(ScriptCall &call);
}

#pragma once

// The `Animator`, `AnimationTrack` and `AnimationBuffer` playback and marker
// methods, Roblox-shaped. Each maps onto the stored rows (`scene/characters/
// Animation.hpp`): there is no second playback type, so a track a method
// started is the same row a property write or the clock moves.
#include <engine/ecs/Entity.hpp>

namespace engine::script {
	class ScriptCall;

	// `ScriptMethods.cpp`'s ownership rule, for the rows animation methods
	// write: a client changes only its own local instances, a server never a
	// client's. Raises otherwise.
	void RequireAnimationOwnership(ScriptCall &call, ecs::Entity instance);

	// `animator:LoadAnimation(animation)` -> AnimationTrack. Creates a new track
	// under the animator every call; reusing one is the caller's job. From a
	// client, or in a replica, the track is a client-local row on any animator.
	// The track is runtime-made: a clone and a portal transfer leave it out.
	void AnimatorLoadAnimation(ScriptCall &call);

	// `track:Play(fadeTime: number?, weight: number?, speed: number?)`, with
	// Roblox's defaults of 0.1, 1 and 1.
	void AnimationTrackPlay(ScriptCall &call);

	// `VideoFrame:Play`, in `GuiMethods.cpp`.
	//
	// @return Whether the subject is a `VideoFrame`. Nothing was done otherwise.
	bool PlayVideo(ScriptCall &call);

	// `track:Stop(fadeTime: number?)`, fading out over 0.1 seconds by default.
	void AnimationTrackStop(ScriptCall &call);

	// `track:AdjustSpeed(speed)`
	void AnimationTrackAdjustSpeed(ScriptCall &call);

	// `track:AdjustWeight(weight, fadeTime: number?)`, 0.1 seconds by default.
	void AnimationTrackAdjustWeight(ScriptCall &call);

	// `track:GetMarkerReachedSignal(name)` -> a signal fired with the marker's
	// name each time the clock crosses it.
	void AnimationTrackGetMarkerReachedSignal(ScriptCall &call);

	// `track:SetMask(bones: { string }?, includeDescendants: boolean?)`. Nil or
	// an empty list clears the mask. A name no bone under the rig carries is
	// refused by name when the track's rig is known.
	void AnimationTrackSetMask(ScriptCall &call);

	// `track:GetMask()` -> { string }, empty when unmasked.
	void AnimationTrackGetMask(ScriptCall &call);

	// `buffer:SetMarkers({ { Name: string, Time: number } })` -> boolean.
	// Replaces the markers of the buffer's clip, sorted by time, and refuses a
	// bad list by name without touching the stored clip.
	void AnimationBufferSetMarkers(ScriptCall &call);

	// `buffer:GetMarkers()` -> { { Name: string, Time: number } } in time order.
	void AnimationBufferGetMarkers(ScriptCall &call);
}

#pragma once

// `Sound`'s methods, and `SoundService:PlayLocalSound`. What they do to a sound
// is `scene/Sounds.hpp`'s; these say whose sound a script may move.
//
// One method table serves every class, so the methods other classes share answer
// whether the subject was a sound and do nothing otherwise.
#include <span>

namespace engine::script {
	class ScriptCall;
	struct InstanceMethod;

	// `sound:Play()`, `sound:Pause()` and `sound:Stop()`.
	// @return Whether the subject is a `Sound`. Nothing was done otherwise.
	//@{
	bool PlaySoundMethod(ScriptCall &call);
	bool PauseSoundMethod(ScriptCall &call);
	bool StopSoundMethod(ScriptCall &call);
	//@}

	// `sound:Resume()`, which no other class has.
	void SoundResume(ScriptCall &call);

	// `SoundService:PlayLocalSound(sound)`: a copy only this client has, heard at
	// one level wherever the sound is, and destroyed once it has played.
	void PlayLocalSound(ScriptCall &call);

	// `SoundService`'s methods. See `SoundService.cpp`.
	std::span<const InstanceMethod> SoundServiceInstanceMethods();
}

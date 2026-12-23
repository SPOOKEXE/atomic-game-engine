#pragma once

// `Play` and `Stop` on a `VisualEffect`, beside the other classes that have them.

#include <engine/script/ScriptCall.hpp>

namespace engine::script {
	// `visualEffect:Play()`. A client that plays a server's effect plays it for itself.
	//
	// @return `false` when the subject is no effect, and nothing was done.
	bool PlayEffectMethod(ScriptCall &call);
	// `visualEffect:Stop(clear?)`. What is in the air finishes, unless `clear`.
	bool StopEffectMethod(ScriptCall &call);
}

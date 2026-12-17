// See `SoundMethods.hpp`.

#include "SoundMethods.hpp"

#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/Signals.hpp>

namespace engine::script {
	namespace {
		// A server never touches a client's own sound. A client may play the
		// server's: it hears the change and nobody else does.
		bool MoveSound(ScriptCall &call, bool (*move)(ecs::Store &, ecs::Entity)) {
			ecs::Store &store = call.World();
			if (!store.Has<scene::Sound>(call.Subject())) return false;
			const bool client = call.Role().Client && !call.Role().Server;
			if (!client && !store.AdoptOnly() && ecs::IsClientLocalInstance(store, call.Subject()))
				call.Raise("server scripts cannot change client-local instances");
			(void)move(store, call.Subject());
			return true;
		}
	}

	bool PlaySoundMethod(ScriptCall &call) {
		return MoveSound(call, scene::PlaySound);
	}

	bool PauseSoundMethod(ScriptCall &call) {
		return MoveSound(call, scene::PauseSound);
	}

	bool StopSoundMethod(ScriptCall &call) {
		return MoveSound(call, scene::StopSound);
	}

	void SoundResume(ScriptCall &call) {
		if (!MoveSound(call, scene::ResumeSound)) call.Raise("Resume needs a Sound");
	}

	void PlayLocalSound(ScriptCall &call) {
		ecs::Store &store = call.World();
		const ecs::Entity sound = call.AsInstance(0);
		if (!store.Has<scene::Sound>(sound)) call.Raise("PlayLocalSound needs a Sound");
		if (!call.Role().Client && !store.AdoptOnly())
			call.Raise("PlayLocalSound can only be called from a client");
		if (scene::PlaySoundCopy(store, sound) == ecs::NULL_ENTITY)
			call.Raise("PlayLocalSound could not create a Sound in this world");
	}

	std::optional<SignalKind> SoundSignalNamed(std::string_view name) {
		if (name == "Loaded") return SignalKind::SoundLoaded;
		if (name == "Played") return SignalKind::SoundPlayed;
		if (name == "Paused") return SignalKind::SoundPaused;
		if (name == "Resumed") return SignalKind::SoundResumed;
		if (name == "Stopped") return SignalKind::SoundStopped;
		if (name == "DidLoop") return SignalKind::SoundDidLoop;
		if (name == "Ended") return SignalKind::SoundEnded;
		return std::nullopt;
	}

	SignalKind SoundSignalOf(scene::SoundEventKind kind) {
		switch (kind) {
		case scene::SoundEventKind::Loaded:
			return SignalKind::SoundLoaded;
		case scene::SoundEventKind::Played:
			return SignalKind::SoundPlayed;
		case scene::SoundEventKind::Paused:
			return SignalKind::SoundPaused;
		case scene::SoundEventKind::Resumed:
			return SignalKind::SoundResumed;
		case scene::SoundEventKind::Stopped:
			return SignalKind::SoundStopped;
		case scene::SoundEventKind::DidLoop:
			return SignalKind::SoundDidLoop;
		case scene::SoundEventKind::Ended:
			break;
		}
		return SignalKind::SoundEnded;
	}
}

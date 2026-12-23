// See `EffectMethods.hpp`.

#include "EffectMethods.hpp"

#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/VisualEffects.hpp>

#include <cstdint>

namespace engine::script {
	namespace {
		// What the caller may move: every machine's copy, or only what this one shows.
		enum class Reach : uint8_t { Nothing, Everyone, Here };

		// A client's call on an effect it did not make stays with it, in one world with
		// the server's scripts too.
		Reach ReachOf(ScriptCall &call) {
			ecs::Store &store = call.World();
			if (!store.Has<effects::VisualEffect>(call.Subject())) return Reach::Nothing;
			const bool client = call.Role().Client && !call.Role().Server;
			if (store.AdoptOnly()) return Reach::Everyone;
			const bool local = ecs::IsClientLocalInstance(store, call.Subject());
			if (!client && local) call.Raise("server scripts cannot change client-local instances");
			return client && !local ? Reach::Here : Reach::Everyone;
		}
	}

	bool PlayEffectMethod(ScriptCall &call) {
		switch (ReachOf(call)) {
		case Reach::Nothing:
			return false;
		case Reach::Everyone:
			return effects::PlayEffect(call.World(), call.Subject());
		case Reach::Here:
			return effects::PlayEffectHere(call.World(), call.Subject());
		}
		return false;
	}

	bool StopEffectMethod(ScriptCall &call) {
		const bool clear = call.OptionalBoolean(0, false);
		switch (ReachOf(call)) {
		case Reach::Nothing:
			return false;
		case Reach::Everyone:
			return effects::StopEffect(call.World(), call.Subject(), clear);
		case Reach::Here:
			return effects::StopEffectHere(call.World(), call.Subject(), clear);
		}
		return false;
	}
}

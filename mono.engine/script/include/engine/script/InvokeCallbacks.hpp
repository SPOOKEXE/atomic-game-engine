#pragma once

// The one callback each `BindableFunction` and `RemoteFunction` side may hold:
// `OnInvoke`, `OnServerInvoke` and `OnClientInvoke`. One table per VM, beside
// its `SignalTable`, because a callback is that VM's.
//
// @tier L9 · shared

#include <engine/ecs/Store.hpp>
#include <engine/script/Signals.hpp>

#include <map>
#include <optional>
#include <string_view>
#include <utility>

namespace engine::script {

	struct HostRole;

	// Which member a callback was assigned to.
	enum class InvokeKind : uint8_t { Bindable, Server, Client };

	// The callback member a name means on this instance, if any.
	std::optional<InvokeKind>
	InvokeKindNamed(const ecs::Store &store, ecs::Entity instance, std::string_view name);

	// Why this side may not assign the member, or null when it may.
	const char *WhyNotAssignable(InvokeKind kind, const HostRole &role);

	// The `OnInvoke` family of callbacks scripts assigned, by instance and member.
	//
	// Holds references only. The VM that made a function releases it.
	class InvokeCallbacks {
	  public:
		// Holds one callback, replacing the last.
		//
		// @return The callback it replaced, which the caller releases.
		std::optional<CallbackRef>
		Set(ecs::Entity instance, InvokeKind kind, std::optional<CallbackRef> callback);

		// The callback, if one is set.
		std::optional<CallbackRef> Find(ecs::Entity instance, InvokeKind kind) const;

		// Forgets a callback whose script is gone.
		void DropCallback(CallbackRef callback);

		// Forgets every callback on an instance that is gone.
		//
		// @param release Called with each, so the VM lets its function go.
		template <class Release> void Sweep(const ecs::Store &store, Release release) {
			for (auto held = Held.begin(); held != Held.end();) {
				if (store.Alive(ecs::Entity(held->first.first))) {
					++held;
					continue;
				}
				release(held->second);
				held = Held.erase(held);
			}
		}

	  private:
		std::map<std::pair<uint64_t, InvokeKind>, CallbackRef> Held;
	};
}

#include <engine/ecs/Classes.hpp>
#include <engine/script/InvokeCallbacks.hpp>
#include <engine/script/Runtime.hpp>

namespace engine::script {

	std::optional<InvokeKind>
	InvokeKindNamed(const ecs::Store &store, ecs::Entity instance, std::string_view name) {
		if (!name.starts_with("On") || !name.ends_with("Invoke") || !store.Alive(instance)) return {};
		static const ecs::ClassId bindable = ecs::Classes::Find(core::Name("BindableFunction"));
		static const ecs::ClassId remote = ecs::Classes::Find(core::Name("RemoteFunction"));
		if (name == "OnInvoke" && store.IsA(instance, bindable)) return InvokeKind::Bindable;
		if (name == "OnServerInvoke" && store.IsA(instance, remote)) return InvokeKind::Server;
		if (name == "OnClientInvoke" && store.IsA(instance, remote)) return InvokeKind::Client;
		return {};
	}

	const char *WhyNotAssignable(InvokeKind kind, const HostRole &role) {
		if (kind == InvokeKind::Server && !role.Server) return "OnServerInvoke can only be set on the server";
		if (kind == InvokeKind::Client && !role.Client) return "OnClientInvoke can only be set on a client";
		return nullptr;
	}

	std::optional<CallbackRef>
	InvokeCallbacks::Set(ecs::Entity instance, InvokeKind kind, std::optional<CallbackRef> callback) {
		const std::pair key{instance.Id, kind};
		const std::optional<CallbackRef> previous = Find(instance, kind);
		if (callback.has_value())
			Held.insert_or_assign(key, *callback);
		else
			Held.erase(key);
		return previous;
	}

	std::optional<CallbackRef> InvokeCallbacks::Find(ecs::Entity instance, InvokeKind kind) const {
		const auto held = Held.find({instance.Id, kind});
		return held != Held.end() ? std::optional(held->second) : std::nullopt;
	}

	void InvokeCallbacks::DropCallback(CallbackRef callback) {
		std::erase_if(Held, [callback](const auto &entry) { return entry.second == callback; });
	}
}

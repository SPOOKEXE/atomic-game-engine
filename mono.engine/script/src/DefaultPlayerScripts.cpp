#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine::script {

	namespace {
		// One file as the instance it becomes.
		struct DefaultInstance {
			// The path under `StarterPlayerScripts`, `/`-separated.
			std::string Path;
			std::string_view Class;
			std::string_view Source;
		};

		bool EndsWith(std::string_view text, std::string_view suffix) {
			return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
		}

		// The folder-to-instance rule `scriptcheck` and `MountModuleTree` use:
		// `init.luau` is its folder, `X.client.luau` a `LocalScript`,
		// `X.server.luau` a `Script`, anything else a `ModuleScript`. Sorted by
		// path, so a parent comes before its children.
		std::vector<DefaultInstance> DefaultInstances() {
			std::vector<DefaultInstance> instances;
			for (const EmbeddedScriptFile &file : DefaultPlayerScriptFiles()) {
				std::string_view path = file.File;
				if (!EndsWith(path, ".luau")) continue;
				path.remove_suffix(5);
				std::string_view klass = "ModuleScript";
				if (EndsWith(path, ".client")) {
					path.remove_suffix(7);
					klass = "LocalScript";
				} else if (EndsWith(path, ".server")) {
					path.remove_suffix(7);
					klass = "Script";
				} else if (path == "init" || EndsWith(path, "/init")) {
					path.remove_suffix(path == "init" ? 4 : 5);
				}
				if (path.empty()) continue;
				instances.push_back({std::string(path), klass, file.Source});
			}
			std::sort(instances.begin(), instances.end(), [](const auto &left, const auto &right) {
				return left.Path < right.Path;
			});
			return instances;
		}
	}

	bool IsEngineDefaultScript(const ecs::Store &store, ecs::Entity instance) {
		const core::Name source = ActiveSourceOf(store, instance);
		return source.IsValid() && source.Text().starts_with(ENGINE_SOURCE_PREFIX);
	}

	ecs::Entity InstallDefaultPlayerScripts(ecs::Store &store) {
		if (store.AdoptOnly()) return ecs::NULL_ENTITY;
		const ecs::Entity starterPlayer = scene::StarterPlayerOf(store);
		const auto *settings = store.Get<scene::StarterPlayerComponent>(starterPlayer);
		if (settings == nullptr || !settings->LoadDefaultPlayerScripts) return ecs::NULL_ENTITY;
		const ecs::Entity scripts =
			scene::ServiceUnder(store, starterPlayer, ecs::Classes::Find(core::Name("StarterPlayerScripts")));
		if (scripts == ecs::NULL_ENTITY ||
			store.FindFirstChild(scripts, PLAYER_MODULE_NAME) != ecs::NULL_ENTITY)
			return ecs::NULL_ENTITY;

		ScriptClass();
		if (store.Resource<SourceCache>() == nullptr) store.SetResource(SourceCache{});

		// Path to instance, for parenting. The root is `StarterPlayerScripts`.
		std::unordered_map<std::string, ecs::Entity> made;
		for (const DefaultInstance &entry : DefaultInstances()) {
			const size_t slash = entry.Path.rfind('/');
			const std::string_view name = slash == std::string::npos
											  ? std::string_view(entry.Path)
											  : std::string_view(entry.Path).substr(slash + 1);
			ecs::Entity parent = scripts;
			if (slash != std::string::npos) {
				const auto found = made.find(entry.Path.substr(0, slash));
				if (found == made.end()) continue;
				parent = found->second;
			} else if (store.FindFirstChild(scripts, name) != ecs::NULL_ENTITY) {
				continue;
			}

			const ecs::Entity instance =
				store.CreateInstance(ecs::Classes::Find(core::Name(entry.Class)), std::string(name));
			if (instance == ecs::NULL_ENTITY) continue;
			const core::Name key(std::string(DEFAULT_PLAYER_SOURCE_PREFIX) + entry.Path + ".luau");
			auto *cache = store.ResourceMutable<SourceCache>();
			if (cache->Find(key) == nullptr) cache->Set(key, entry.Source);
			SetSourcePath(store, instance, key);
			if (!store.SetParent(instance, parent)) {
				store.DestroyInstance(instance);
				continue;
			}
			made.emplace(entry.Path, instance);
		}

		const auto module = made.find(std::string(PLAYER_MODULE_NAME));
		if (module == made.end()) return ecs::NULL_ENTITY;
		const auto controller = made.find(std::string(PLAYER_MODULE_NAME) + "/CharacterController");
		scene::StarterPlayerComponent updated = *store.Get<scene::StarterPlayerComponent>(starterPlayer);
		if (controller != made.end() && !store.Alive(updated.CharacterController)) {
			updated.CharacterController = controller->second;
			store.Set(starterPlayer, updated);
		}
		return module->second;
	}
}

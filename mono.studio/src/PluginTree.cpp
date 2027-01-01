// A script plugin's instance subtree: the `Plugin` object under
// `PluginGuiService`, its folder mirrored as instances, and the string
// `require` that walks that tree.
//
// **The tree is what the plugin is, and the files are how it was written.** A
// plugin may be one script, a folder of instances that includes scripts, or
// several scripts under one parent, and all three become the same shape here:
// a `Plugin` instance with the scripts and everything else parented to it,
// which is Roblox's model. A `.model.json`, `.rbxm` or `.rbxmx` file becomes the
// instances it describes, built as a Rojo sync builds it. `require("./a")` resolves over that tree rather
// than over the disk, so it returns the same module as `require(script.Parent.a)`.
//
// Not a second source of truth for the files: every script carries the program
// it was built with, and `PluginReload` rebuilds the whole tree when any file
// under the plugin's folder changes.

#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/RequirePath.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <studio/Config.hpp>
#include <studio/Plugins.hpp>
#include <studio/RojoSync.hpp>
#include <system_error>
#include <vector>

namespace studio {

	using engine::ecs::Entity;
	using engine::ecs::Store;

	namespace {
		// A plugin tree is local to the process that runs it: never saved and
		// never replicated. So a replica builds it in the predicted range, the
		// only range a replica owns, and replica authority over the game's own
		// instances is untouched.
		Entity MakeLocalInstance(Store &store, engine::ecs::ClassId type, std::string_view name) {
			return store.AdoptOnly() ? store.CreatePredictedInstance(type, name)
									 : store.CreateInstance(type, name);
		}

		bool ReadFile(const std::filesystem::path &path, std::string &out) {
			std::ifstream file(path, std::ios::binary);
			if (!file) return false;
			std::ostringstream contents;
			contents << file.rdbuf();
			out = contents.str();
			return true;
		}

		bool EndsWith(std::string_view text, std::string_view suffix) {
			return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
		}

		// What a file becomes. Empty class means the file is not mirrored.
		struct FileShape {
			engine::ecs::ClassId Class;
			std::string Name;
		};

		FileShape ShapeOf(const std::string &file) {
			for (const std::string_view extension : {".luau", ".lua", ".js"}) {
				if (!EndsWith(file, extension)) continue;
				const std::string stem = file.substr(0, file.size() - extension.size());
				if (EndsWith(stem, ".server")) {
					return {engine::script::ScriptClass(), stem.substr(0, stem.size() - 7)};
				}
				if (EndsWith(stem, ".client")) {
					return {engine::script::LocalScriptClass(), stem.substr(0, stem.size() - 7)};
				}
				return {engine::script::ModuleScriptClass(), stem};
			}
			return {};
		}

		engine::script::Language LanguageOfFile(const std::filesystem::path &file) {
			return file.extension() == ".js" ? engine::script::Language::JavaScript
											 : engine::script::Language::Luau;
		}

		// The init file that makes a folder a script, if it has one.
		std::filesystem::path InitOf(const std::filesystem::path &folder) {
			for (const char *name :
				 {"init.luau",
				  "init.server.luau",
				  "init.client.luau",
				  "init.lua",
				  "init.server.lua",
				  "init.client.lua",
				  "init.js",
				  "init.server.js",
				  "init.client.js"}) {
				std::error_code failed;
				if (std::filesystem::is_regular_file(folder / name, failed)) return folder / name;
			}
			return {};
		}

		struct Mirror {
			LoadedPlugin &Plugin;
			Store &World;
			std::filesystem::path Main;
			Entity MainScript;
			std::vector<Entity> Scripts;

			// One script instance carrying its file's program.
			Entity
			MakeScript(engine::ecs::ClassId type, std::string_view name, const std::filesystem::path &file) {
				if (file == Main) type = engine::script::ScriptClass();
				const Entity script = MakeLocalInstance(World, type, name);
				if (script == engine::ecs::NULL_ENTITY) return script;

				// An absolute path, so it can never collide with a game's own
				// relative source paths in the world's cache.
				const engine::core::Name path(
					std::filesystem::absolute(file).lexically_normal().generic_string()
				);
				engine::script::SetSourcePath(World, script, path);
				std::string text;
				if (ReadFile(file, text)) World.Set(script, engine::script::Program{path, std::move(text)});
				Plugin.Files[script.Id] = file.lexically_relative(Plugin.Root).generic_string();

				if (file == Main) {
					MainScript = script;
				} else if ((type == engine::script::ScriptClass() ||
							type == engine::script::LocalScriptClass()) &&
						   LanguageOfFile(file) == Plugin.Language) {
					// A script in the other language stays an instance and
					// does not run: one runtime runs one language.
					Scripts.push_back(script);
				}
				return script;
			}

			// A Rojo model file as the instances it describes, through the same
			// builder a project sync uses. What it could not build is logged.
			void Model(const std::filesystem::path &file, Entity parent) {
				RojoSyncReport report;
				const std::string key =
					std::filesystem::absolute(file.parent_path()).lexically_normal().generic_string() + "/";
				const Entity model = BuildRojoModelFile(
					World,
					file,
					key,
					report,
					World.AdoptOnly() ? engine::script::InstanceRange::Predicted
									  : engine::script::InstanceRange::Authoritative
				);
				for (const std::string &note : report.Notes) {
					ENGINE_WARN("plugin '{}': {}", Plugin.Manifest.Name, note);
				}
				for (const std::string &missing : report.Missing) {
					ENGINE_WARN("plugin '{}': could not read {}", Plugin.Manifest.Name, missing);
				}
				if (model != engine::ecs::NULL_ENTITY) World.SetParent(model, parent);
			}

			// Mirrors `folder`'s entries under `parent`, leaving out `init`,
			// the file that already became `parent` itself.
			void Folder(
				const std::filesystem::path &folder, Entity parent, const std::filesystem::path &init = {}
			) {
				std::vector<std::filesystem::path> entries;
				std::error_code failed;
				for (const auto &entry : std::filesystem::directory_iterator(folder, failed)) {
					entries.push_back(entry.path());
				}
				// Sorted, so a plugin's scripts run in the same order on every disk.
				std::sort(entries.begin(), entries.end());

				for (const std::filesystem::path &entry : entries) {
					const std::string name = entry.filename().string();
					if (name.empty() || name.front() == '.' || name == "plugin.json") continue;

					if (std::filesystem::is_directory(entry, failed)) {
						const std::filesystem::path childInit = InitOf(entry);
						Entity node;
						if (!childInit.empty()) {
							node = MakeScript(ShapeOf(childInit.filename().string()).Class, name, childInit);
						} else {
							node = MakeLocalInstance(World, FolderClass(), name);
						}
						if (node == engine::ecs::NULL_ENTITY) continue;
						World.SetParent(node, parent);
						Folder(entry, node, childInit);
						continue;
					}

					if (entry == init) continue;
					if (EndsWith(name, ".model.json") || EndsWith(name, ".rbxm") ||
						EndsWith(name, ".rbxmx")) {
						Model(entry, parent);
						continue;
					}
					const FileShape shape = ShapeOf(name);
					if (!shape.Class.IsValid() && entry != Main) continue;
					const engine::ecs::ClassId type =
						shape.Class.IsValid() ? shape.Class : engine::script::ScriptClass();
					const Entity script =
						MakeScript(type, shape.Name.empty() ? entry.stem().string() : shape.Name, entry);
					if (script != engine::ecs::NULL_ENTITY) World.SetParent(script, parent);
				}
			}
		};

		// The `Plugin` instance holding `instance`, or null.
		Entity PluginRootOf(const Store &store, Entity instance, Entity root) {
			for (Entity at = instance; at != engine::ecs::NULL_ENTITY; at = store.ParentOf(at)) {
				if (at == root) return root;
			}
			return engine::ecs::NULL_ENTITY;
		}
	}

	PluginInstanceTree::~PluginInstanceTree() {
		Reset();
	}

	PluginInstanceTree::PluginInstanceTree(PluginInstanceTree &&other) noexcept
		: World(other.World), Root(other.Root) {
		other.World = nullptr;
		other.Root = engine::ecs::NULL_ENTITY;
	}

	PluginInstanceTree &PluginInstanceTree::operator=(PluginInstanceTree &&other) noexcept {
		if (this != &other) {
			Reset();
			World = other.World;
			Root = other.Root;
			other.World = nullptr;
			other.Root = engine::ecs::NULL_ENTITY;
		}
		return *this;
	}

	void PluginInstanceTree::Reset() {
		// The whole subtree: `Destroy` would free the root alone and leave the
		// plugin's scripts, toolbars and actions behind as orphan roots in a
		// world the plugin no longer runs in.
		if (World != nullptr && Root != engine::ecs::NULL_ENTITY && World->Alive(Root)) {
			World->DestroyInstance(Root);
		}
		World = nullptr;
		Root = engine::ecs::NULL_ENTITY;
	}

	Entity EnsurePluginGuiService(Store &store) {
		engine::script::ScriptClass();
		Entity service = store.FindFirstRoot("PluginGuiService");
		if (service == engine::ecs::NULL_ENTITY) {
			const engine::ecs::ClassId type =
				engine::ecs::Classes::Find(engine::core::Name("PluginGuiService"));
			service = MakeLocalInstance(store, type, "PluginGuiService");
			if (service == engine::ecs::NULL_ENTITY) return service;
		}

		// **Transient, because a world document skips that tag and not
		// `NotArchivable`.** A plugin tree in the Play snapshot would come back
		// on Stop beside the one the reloaded plugins build, one more copy per
		// Stop. Tagged when found too, for a world whose file carries a service
		// saved without the tag.
		store.Set(service, engine::ecs::NotArchivable{});
		store.Set(service, engine::scene::TransientComponent{});
		return service;
	}

	std::vector<Entity> BuildPluginInstances(LoadedPlugin &plugin, Store &store) {
		plugin.Tree.Reset();
		plugin.Files.clear();

		const Entity service = EnsurePluginGuiService(store);
		const engine::ecs::ClassId pluginClass = engine::ecs::Classes::Find(engine::core::Name("Plugin"));
		const Entity root = MakeLocalInstance(store, pluginClass, plugin.Manifest.Name);
		if (root == engine::ecs::NULL_ENTITY) return {};
		store.Set(root, engine::ecs::NotArchivable{});
		store.SetParent(root, service);
		plugin.Tree = PluginInstanceTree(store, root);

		Mirror mirror{plugin, store, (plugin.Root / plugin.Manifest.Main).lexically_normal(), {}, {}};
		mirror.Folder(plugin.Root, root);

		std::vector<Entity> scripts;
		if (mirror.MainScript != engine::ecs::NULL_ENTITY) scripts.push_back(mirror.MainScript);
		scripts.insert(scripts.end(), mirror.Scripts.begin(), mirror.Scripts.end());
		return scripts;
	}

	bool ResolvePluginRequire(
		const LoadedPlugin &plugin,
		const Store &store,
		Entity requirer,
		std::string_view path,
		Entity &module,
		std::string &error
	) {
		const Entity root = plugin.Tree.Instance();
		const std::string quoted = "require('" + std::string(path) + "')";
		if (root == engine::ecs::NULL_ENTITY ||
			PluginRootOf(store, requirer, root) == engine::ecs::NULL_ENTITY) {
			error = quoted + " is only resolved inside plugin '" + plugin.Manifest.Name + "'";
			return false;
		}

		const engine::script::RequirePathResolution found =
			engine::script::WalkRequirePath(store, requirer, path, root);
		switch (found.Failure) {
		case engine::script::RequirePathFailure::None:
			module = found.Found;
			return true;
		case engine::script::RequirePathFailure::Prefix:
			error = quoted + " must start with ./, ../ or @self/";
			return false;
		case engine::script::RequirePathFailure::Leaves:
			error = quoted + " leaves plugin '" + plugin.Manifest.Name + "'";
			return false;
		case engine::script::RequirePathFailure::Missing: {
			const auto here = plugin.Files.find(requirer.Id);
			error = quoted + " in plugin '" + plugin.Manifest.Name + "': no '" + found.Part + "'" +
					(here != plugin.Files.end() ? " (from " + here->second + ")" : std::string());
			return false;
		}
		case engine::script::RequirePathFailure::NotModule:
			error = quoted + " in plugin '" + plugin.Manifest.Name + "' names '" +
					std::string(store.InstanceNameOf(found.Found).Text()) + "', which is not a ModuleScript";
			return false;
		}
		return false;
	}

	std::filesystem::path PluginSettingsPath(const PluginPresentation &plugin) {
		return ConfigRoot() / "plugin-settings" / (PluginIdentity(plugin) + ".json");
	}

	void UnloadPlugins(std::vector<LoadedPlugin> &plugins) {
		for (LoadedPlugin &plugin : plugins) {
			const Entity instance = plugin.Tree.Instance();
			if (!plugin.Running || plugin.Vm == nullptr || instance == engine::ecs::NULL_ENTITY) continue;
			if (!plugin.Vm->FireHostEvent(instance, "Unloading", {})) {
				const std::string &error = plugin.Vm->LastError();
				if (!error.empty())
					ENGINE_WARN("plugin '{}' Unloading raised: {}", plugin.Manifest.Name, error);
			}
		}
		plugins.clear();
	}
}

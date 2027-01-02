#include "RobloxImportText.hpp"

#include <engine/bake/RobloxModel.hpp>

#include <algorithm>
#include <array>
#include <deque>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <studio/RobloxImport.hpp>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace studio {
	namespace {
		constexpr size_t NO_SCRIPT = static_cast<size_t>(-1);

		// One instance the project describes. Only ready scripts and what holds
		// them are described; everything else stays in the place.
		struct RojoDescribed {
			const engine::bake::RobloxInstance *Instance = nullptr;
			// Row in `RobloxModel::Scripts`, or `NO_SCRIPT` for a container.
			size_t Script = NO_SCRIPT;
			std::vector<RojoDescribed> Children;
		};

		// One file of the project besides the scripts and the project document.
		struct RojoMetaFile {
			std::filesystem::path Path;
			nlohmann::json Document;
		};

		struct RobloxRojoPlan {
			std::vector<RobloxRojoSubject> Subjects;
			std::vector<RojoMetaFile> MetaFiles;
			// The project document's `tree`.
			nlohmann::json Tree;
		};

		bool IsRojoServiceRoot(std::string_view className) {
			if (className.size() >= 7 && className.substr(className.size() - 7) == "Service") {
				return true;
			}
			constexpr std::array<std::string_view, 10> ROOTS{
				"Workspace",
				"ReplicatedFirst",
				"ReplicatedStorage",
				"ServerStorage",
				"StarterGui",
				"StarterPack",
				"StarterPlayer",
				"Teams",
				"Lighting",
				"Chat",
			};
			return std::find(ROOTS.begin(), ROOTS.end(), className) != ROOTS.end();
		}

		const char *RojoScriptSuffix(std::string_view className) {
			if (className == "Script") {
				return ".server.luau";
			}
			if (className == "LocalScript") {
				return ".client.luau";
			}
			return className == "ModuleScript" ? ".luau" : nullptr;
		}

		const engine::bake::RobloxValue *
		ImportedProperty(const engine::bake::RobloxInstance &instance, std::string_view name) {
			for (const engine::bake::RobloxProperty &property : instance.Properties) {
				if (property.Name == name) {
					return &property.Value;
				}
			}
			return nullptr;
		}

		// Whether bytes are UTF-8. Rojo fails a whole build over one file that is
		// not, and a JSON document cannot hold a name that is not.
		bool IsUtf8(std::string_view text) {
			for (size_t index = 0; index < text.size();) {
				const auto first = static_cast<unsigned char>(text[index++]);
				if (first < 0x80) {
					continue;
				}
				const size_t extra = first >= 0xC2 && first <= 0xDF	  ? 1
									 : first >= 0xE0 && first <= 0xEF ? 2
									 : first >= 0xF0 && first <= 0xF4 ? 3
																	  : 0;
				if (extra == 0 || index + extra > text.size()) {
					return false;
				}
				const auto second = static_cast<unsigned char>(text[index]);
				// Overlong forms, surrogates and values past U+10FFFF all show in
				// the second byte.
				if ((first == 0xE0 && second < 0xA0) || (first == 0xED && second > 0x9F) ||
					(first == 0xF0 && second < 0x90) || (first == 0xF4 && second > 0x8F)) {
					return false;
				}
				for (size_t part = 0; part < extra; part++) {
					if ((static_cast<unsigned char>(text[index++]) & 0xC0) != 0x80) {
						return false;
					}
				}
			}
			return true;
		}

		// The properties Rojo would otherwise give their default. It writes
		// `RunContext` on every `.server.luau`, so a live sync would reset one
		// this does not name.
		nlohmann::json ScriptProperties(const engine::bake::RobloxInstance &script) {
			nlohmann::json properties = nlohmann::json::object();
			const engine::bake::RobloxValue *disabled = ImportedProperty(script, "Disabled");
			if (disabled != nullptr && disabled->Kind() == engine::bake::RobloxValueKind::Bool &&
				disabled->As<bool>()) {
				properties["Disabled"] = true;
			}
			const engine::bake::RobloxValue *context = ImportedProperty(script, "RunContext");
			if (context != nullptr && context->Kind() == engine::bake::RobloxValueKind::Text &&
				context->As<std::string>() != "Legacy") {
				properties["RunContext"] = context->As<std::string>();
			}
			return properties;
		}

		// Whether a script is `Name/init.luau` rather than `Name.luau`: always
		// when it holds scripts, and also where Rojo reads the plain file wrong.
		// A file named `init` becomes its folder, a module named `Tool.server`
		// becomes a `Script`, and Rojo puts the metadata of `Boot/Boot.luau` on
		// `Boot/init.luau` too.
		bool NeedsOwnFolder(const RojoDescribed &script, const engine::bake::RobloxInstance *holder) {
			const std::string name = Lowercase(script.Instance->Name);
			if (!script.Children.empty() || name == "init") {
				return true;
			}
			if (holder != nullptr && RojoScriptSuffix(holder->ClassName) != nullptr &&
				Lowercase(holder->Name) == name) {
				return true;
			}
			return script.Instance->ClassName == "ModuleScript" &&
				   (name.ends_with(".server") || name.ends_with(".client") || name.ends_with(".plugin"));
		}

		// Decides which scripts a project can hold, then where each one goes.
		class RojoPlanner {
		  public:
			explicit RojoPlanner(const engine::bake::RobloxModel &model) : Model(model) {
				Plan.Subjects.reserve(model.Scripts.size());
				for (size_t index = 0; index < model.Scripts.size(); index++) {
					RobloxRojoSubject subject;
					subject.InstancePath = model.Scripts[index].InstancePath;
					subject.ClassName = model.Scripts[index].ClassName;
					subject.Reason = "not attached to a decoded script instance";
					Plan.Subjects.push_back(std::move(subject));
					Rows[Plan.Subjects.back().InstancePath].push_back(index);
				}
			}

			RobloxRojoPlan Build() {
				std::vector<RojoDescribed> services;
				for (const engine::bake::RobloxInstance &root : Model.Roots) {
					std::optional<RojoDescribed> described = Describe(root, {});
					if (!described) {
						continue;
					}
					if (described->Script != NO_SCRIPT || !IsRojoServiceRoot(root.ClassName)) {
						Refuse(*described, root.Name + " is not a supported Roblox service");
						continue;
					}
					services.push_back(std::move(*described));
				}
				RefuseClashes(Model.Roots, services, nullptr);

				Plan.Tree = {{"$className", "DataModel"}, {"$ignoreUnknownInstances", true}};
				for (const RojoDescribed &service : services) {
					PlaceInProject(service, "src", nullptr, Plan.Tree);
				}
				return std::move(Plan);
			}

		  private:
			// Marks every script of a subtree invalid. The reason names the
			// instance at fault, which may be above the script.
			void Refuse(const RojoDescribed &node, const std::string &reason) {
				if (node.Script != NO_SCRIPT) {
					Plan.Subjects[node.Script].Reason = reason;
				}
				for (const RojoDescribed &child : node.Children) {
					Refuse(child, reason);
				}
			}

			// The row of a script instance. Rows and instances both come in tree
			// order, so scripts that share a path pair up by turn.
			size_t TakeRow(const engine::bake::RobloxInstance &script, const std::string &path) {
				const engine::bake::RobloxValue *source = ImportedProperty(script, "Source");
				if (source == nullptr || source->Kind() != engine::bake::RobloxValueKind::Text) {
					return NO_SCRIPT;
				}
				const auto rows = Rows.find(path);
				if (rows == Rows.end() || rows->second.empty()) {
					return NO_SCRIPT;
				}
				const size_t row = rows->second.front();
				rows->second.pop_front();
				return row;
			}

			// The part of a subtree a project can hold, or nothing. Works from
			// the leaves up, so a clash counts only between instances that both
			// still hold a ready script.
			std::optional<RojoDescribed>
			Describe(const engine::bake::RobloxInstance &node, const std::string &above) {
				const std::string path = above.empty() ? node.Name : above + "/" + node.Name;
				const bool script = RojoScriptSuffix(node.ClassName) != nullptr;
				RojoDescribed described{&node, script ? TakeRow(node, path) : NO_SCRIPT, {}};
				for (const engine::bake::RobloxInstance &child : node.Children) {
					if (std::optional<RojoDescribed> inner = Describe(child, path)) {
						described.Children.push_back(std::move(*inner));
					}
				}
				RefuseClashes(node.Children, described.Children, &node);

				if (script && described.Script == NO_SCRIPT) {
					Refuse(described, node.Name + " has no source to write");
					return std::nullopt;
				}
				if (!script && described.Children.empty()) {
					return std::nullopt;
				}
				if (!IsPortableRojoName(node.Name)) {
					Refuse(
						described,
						(IsUtf8(node.Name) ? node.Name : "a name that is not UTF-8") +
							" is not a safe Rojo file name"
					);
					return std::nullopt;
				}
				if (script) {
					RobloxRojoSubject &subject = Plan.Subjects[described.Script];
					if (subject.ClassName != node.ClassName) {
						Refuse(described, "decoded script class does not match its hierarchy");
						return std::nullopt;
					}
					if (!IsUtf8(Model.Scripts[described.Script].Source)) {
						Refuse(
							described, "the source of " + node.Name + " is not UTF-8, which Rojo cannot read"
						);
						return std::nullopt;
					}
				}
				return described;
			}

			// Refuses described siblings that a project cannot tell apart, and
			// drops them from `described`.
			//
			// Rojo finds a live instance by name and class, so a sibling that
			// shares both is ambiguous even when it holds no script. A sibling of
			// another class is only in the way when the project describes it too.
			void RefuseClashes(
				const std::vector<engine::bake::RobloxInstance> &siblings,
				std::vector<RojoDescribed> &described,
				const engine::bake::RobloxInstance *holder
			) {
				if (described.empty() || siblings.size() < 2) {
					return;
				}
				std::unordered_map<std::string, size_t> twins;
				for (const engine::bake::RobloxInstance &sibling : siblings) {
					twins[sibling.ClassName + "\n" + sibling.Name]++;
				}
				std::vector<std::string> reasons(described.size());
				std::unordered_map<std::string, size_t> claims;
				for (size_t index = 0; index < described.size(); index++) {
					const engine::bake::RobloxInstance &node = *described[index].Instance;
					if (twins[node.ClassName + "\n" + node.Name] > 1) {
						reasons[index] = "ambiguous: more than one " + node.ClassName + " named " +
										 node.Name + " in the same parent";
						continue;
					}
					const auto claim = [&](const std::string &name) {
						const auto [known, added] = claims.try_emplace(Lowercase(name), index);
						if (added || known->second == index) {
							return;
						}
						const std::string &other = described[known->second].Instance->Name;
						const std::string reason = "ambiguous: " + other + " and " + node.Name +
												   " in the same parent need the same name on disk";
						reasons[index] = reason;
						reasons[known->second] = reason;
					};
					claim(node.Name);
					if (described[index].Script != NO_SCRIPT && !NeedsOwnFolder(described[index], holder)) {
						claim(node.Name + RojoScriptSuffix(node.ClassName));
						claim(node.Name + ".meta.json");
					}
				}
				std::vector<RojoDescribed> kept;
				for (size_t index = 0; index < described.size(); index++) {
					if (reasons[index].empty()) {
						kept.push_back(std::move(described[index]));
					} else {
						Refuse(described[index], reasons[index]);
					}
				}
				described = std::move(kept);
			}

			// Writes one service, container or outermost script into the project
			// document, as a child of `parent`.
			//
			// A script node carries no `$className`: Rojo refuses one beside a
			// `$path` that is not a plain folder. `$ignoreUnknownInstances` keeps
			// a live sync from deleting what the project does not describe. Rojo
			// clears it on a node with `$path`, so it is spelled out everywhere
			// and a `$path` added later by hand deletes nothing.
			void PlaceInProject(
				const RojoDescribed &node,
				const std::filesystem::path &directory,
				const engine::bake::RobloxInstance *holder,
				nlohmann::json &parent
			) {
				nlohmann::json &entry = parent[node.Instance->Name];
				entry["$ignoreUnknownInstances"] = true;
				if (node.Script != NO_SCRIPT) {
					entry["$path"] = PlaceOnDisk(node, directory, holder).generic_string();
					return;
				}
				entry["$className"] = node.Instance->ClassName;
				for (const RojoDescribed &child : node.Children) {
					PlaceInProject(child, directory / node.Instance->Name, node.Instance, entry);
				}
			}

			// Gives a script and all it holds their files. Inside a script the
			// folders are the hierarchy, and `init.meta.json` carries what a
			// project node would say.
			// Returns the file or folder that stands for the instance.
			std::filesystem::path PlaceOnDisk(
				const RojoDescribed &node,
				const std::filesystem::path &directory,
				const engine::bake::RobloxInstance *holder
			) {
				const engine::bake::RobloxInstance &instance = *node.Instance;
				const std::filesystem::path folder = directory / instance.Name;
				const bool script = node.Script != NO_SCRIPT;
				const bool file = script && !NeedsOwnFolder(node, holder);

				nlohmann::json meta = nlohmann::json::object();
				if (!instance.Children.empty()) {
					meta["ignoreUnknownInstances"] = true;
				}
				std::filesystem::path place = folder;
				if (script) {
					RobloxRojoSubject &subject = Plan.Subjects[node.Script];
					const std::string suffix = RojoScriptSuffix(instance.ClassName);
					if (file) {
						place = directory / (instance.Name + suffix);
					}
					subject.SourcePath = file ? place : folder / ("init" + suffix);
					subject.Valid = true;
					subject.Reason.clear();
					if (nlohmann::json properties = ScriptProperties(instance); !properties.empty()) {
						meta["properties"] = std::move(properties);
					}
				} else if (instance.ClassName != "Folder") {
					meta["className"] = instance.ClassName;
				}
				if (!meta.empty()) {
					Plan.MetaFiles.push_back(
						{file ? directory / (instance.Name + ".meta.json") : folder / "init.meta.json",
						 std::move(meta)}
					);
				}
				for (const RojoDescribed &child : node.Children) {
					PlaceOnDisk(child, folder, &instance);
				}
				return place;
			}

			const engine::bake::RobloxModel &Model;
			RobloxRojoPlan Plan;
			// Rows of `Model.Scripts` by path, not yet paired with an instance.
			std::unordered_map<std::string, std::deque<size_t>> Rows;
		};

		// `emitLegacyScripts` is written out because Rojo 8 is to change its
		// default, which would turn every `LocalScript` into a `Script`.
		nlohmann::json RojoProjectDocument(nlohmann::json tree, std::string_view projectName) {
			return {
				{"name", projectName.empty() ? "RobloxPlace" : std::string(projectName)},
				{"emitLegacyScripts", true},
				{"tree", std::move(tree)},
			};
		}

		// Writes one new file with its folders. False when the disk refuses.
		bool WriteProjectFile(const std::filesystem::path &target, std::string_view text) {
			std::error_code failed;
			std::filesystem::create_directories(target.parent_path(), failed);
			std::ofstream out(target, std::ios::binary | std::ios::trunc);
			out.write(text.data(), static_cast<std::streamsize>(text.size()));
			out.close();
			return !failed && !out.fail();
		}

		// A document as the text of its file. A project name that is not UTF-8
		// loses those bytes; every other text was checked before.
		std::string DocumentText(const nlohmann::json &document) {
			return document.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
		}
	}

	bool IsPortableRojoName(std::string_view name) {
		if (name.empty() || name == "." || name == ".." || name.front() == '.' || name.front() == '$' ||
			name.back() == '.' || name.back() == ' ' || !IsUtf8(name)) {
			return false;
		}
		for (const unsigned char character : name) {
			if (character < 32 || std::string_view("<>:\"/\\|?*").find(character) != std::string_view::npos) {
				return false;
			}
		}

		// A folder that holds one of these becomes a script or another project.
		const std::string folded = Lowercase(name);
		if (folded.starts_with("init.") || folded.starts_with("default.project.")) {
			return false;
		}

		std::string reserved = folded.substr(0, folded.find('.'));
		if (reserved == "con" || reserved == "prn" || reserved == "aux" || reserved == "nul") {
			return false;
		}
		return !(
			reserved.size() == 4 && (reserved.substr(0, 3) == "com" || reserved.substr(0, 3) == "lpt") &&
			reserved[3] >= '1' && reserved[3] <= '9'
		);
	}

	std::vector<RobloxRojoSubject> RobloxRojoSubjects(const engine::bake::RobloxModel &model) {
		return RojoPlanner(model).Build().Subjects;
	}

	bool SetupRobloxRojoProject(
		const engine::bake::RobloxModel &model,
		const std::filesystem::path &destination,
		std::string_view projectName,
		RobloxRojoSetupResult &out,
		std::string &error
	) {
		RobloxRojoPlan plan = RojoPlanner(model).Build();
		const size_t ready = static_cast<size_t>(
			std::count_if(plan.Subjects.begin(), plan.Subjects.end(), [](const RobloxRojoSubject &subject) {
				return subject.Valid;
			})
		);
		if (ready == 0) {
			error = "a Rojo project can hold none of the recovered scripts";
			return false;
		}

		std::error_code filesystemError;
		const bool destinationExists = std::filesystem::exists(destination, filesystemError);
		if (filesystemError) {
			error = "could not inspect " + destination.string() + ": " + filesystemError.message();
			return false;
		}
		if (destinationExists) {
			error = destination.string() + " already exists; no files were overwritten";
			return false;
		}
		const std::filesystem::path parent = destination.has_parent_path()
												 ? destination.parent_path()
												 : std::filesystem::current_path(filesystemError);
		const bool parentIsDirectory =
			!filesystemError && std::filesystem::is_directory(parent, filesystemError);
		if (filesystemError || !parentIsDirectory) {
			error = "Rojo project parent is not a directory: " + parent.string();
			return false;
		}

		std::filesystem::path staging = destination;
		staging += ".atomic-setup";
		const bool stagingExists = std::filesystem::exists(staging, filesystemError);
		if (filesystemError) {
			error = "could not inspect " + staging.string() + ": " + filesystemError.message();
			return false;
		}
		if (stagingExists) {
			error = staging.string() + " already exists; remove the stale setup folder first";
			return false;
		}
		if (!std::filesystem::create_directories(staging, filesystemError) || filesystemError) {
			error = "could not create " + staging.string();
			return false;
		}

		const auto fail = [&](std::string reason) {
			error = std::move(reason);
			std::error_code ignored;
			std::filesystem::remove_all(staging, ignored);
			return false;
		};

		for (size_t index = 0; index < plan.Subjects.size(); index++) {
			const RobloxRojoSubject &subject = plan.Subjects[index];
			if (!subject.Valid) {
				continue;
			}
			const std::filesystem::path target = staging / subject.SourcePath;
			if (!WriteProjectFile(target, model.Scripts[index].Source)) {
				return fail("could not write " + target.string());
			}
		}
		for (const RojoMetaFile &meta : plan.MetaFiles) {
			const std::filesystem::path target = staging / meta.Path;
			if (!WriteProjectFile(target, DocumentText(meta.Document))) {
				return fail("could not write " + target.string());
			}
		}
		const std::filesystem::path stagedProject = staging / "default.project.json";
		if (!WriteProjectFile(
				stagedProject, DocumentText(RojoProjectDocument(std::move(plan.Tree), projectName))
			)) {
			return fail("could not write " + stagedProject.string());
		}

		std::filesystem::rename(staging, destination, filesystemError);
		if (filesystemError) {
			return fail("could not finish " + destination.string() + ": " + filesystemError.message());
		}

		RobloxRojoSetupResult candidate;
		candidate.ProjectFile = destination / "default.project.json";
		candidate.ScriptsWritten = ready;
		candidate.Subjects = std::move(plan.Subjects);
		out = std::move(candidate);
		error.clear();
		return true;
	}
}

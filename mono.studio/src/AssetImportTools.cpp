#include "AssetImportTools.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>

namespace studio {

	namespace {
		using nlohmann::json;

		constexpr size_t NOTES_SHOWN = 100;

		json TextList(const char *what) {
			return json{{"type", "array"}, {"items", json{{"type", "string"}}}, {"description", what}};
		}

		bool ReadTexts(
			const json &arguments, const char *name, std::vector<std::string> &out, std::string &failure
		) {
			const auto held = arguments.find(name);
			if (held == arguments.end()) return true;
			if (!held->is_array()) {
				failure = std::string(name) + " is a list of strings";
				return false;
			}
			for (const json &row : *held) {
				if (!row.is_string() || row.get_ref<const std::string &>().empty()) {
					failure = std::string(name) + " is a list of strings";
					return false;
				}
				out.push_back(row.get<std::string>());
			}
			return true;
		}

		json Shown(const AssetImportResult &result) {
			const assetc::Report &report = result.Report;
			json notes = json::array();
			for (size_t index = 0; index < std::min(report.Notes.size(), NOTES_SHOWN); index++) {
				const assetc::Note &note = report.Notes[index];
				notes.push_back(
					json{
						{"severity", engine::bake::Describe(note.Severity)},
						{"file", note.File},
						{"node", note.Node},
						{"reason", note.Reason},
					}
				);
			}
			json assets = json::array();
			for (const assetc::Baked &row : report.Assets)
				if (!row.Output.empty() && engine::assets::IsAuthored(row.Output))
					assets.push_back(row.Output);
			return json{
				{"ticket", result.Ticket},
				{"state", Describe(result.Stage)},
				{"summary", Summary(result)},
				{"copied", result.Copied},
				{"duplicates", result.Duplicates},
				{"cooked", report.Cooked},
				{"reused", report.Reused},
				{"removed", report.Removed},
				{"failures", report.Failures},
				{"loaded", result.Loaded},
				{"assets", std::move(assets)},
				{"notes", std::move(notes)},
				{"notesTotal", report.Notes.size()},
			};
		}
	}

	std::vector<engine::control::Tool>
	AssetImportTools(AssetImports &imports, const ContentSources &content) {
		std::vector<engine::control::Tool> tools;
		tools.push_back({
			"asset_import",
			"Copies files or folders into the content store and cooks them in the background: glTF, FBX, "
			"Blender, OBJ, PMX, Photoshop and image files, materials and image graphs. Returns a ticket at "
			"once; poll asset_import_status with it. `everything` cooks each source in the store that "
			"changed and removes outputs whose source is gone.",
			[] {
				return json{
					{"type", "object"},
					{"properties",
					 json{
						 {"files", TextList("Paths of files or folders on this machine.")},
						 {"everything", json{{"type", "boolean"}}},
						 {"profiles",
						  json{
							  {"type", "array"},
							  {"items",
							   json{
								   {"type", "string"},
								   {"enum", json::array({"desktop", "mobile", "vr"})},
							   }},
							  {"description",
							   "Also write copies for these machines. Defaults to the assets panel's choice."}
						  }},
						 {"mesh_lods",
						  json{
							  {"type", "boolean"},
							  {"description", "Also write levels of detail. Defaults to the panel's choice."}
						  }},
					 }},
					{"additionalProperties", false},
				};
			},
			[&imports, &content](const json &arguments, std::string &failure) -> json {
				AssetImportRequest request;
				request.Profiles = content.CookProfiles;
				request.MeshLods = content.CookMeshLods;
				std::vector<std::string> files;
				std::vector<std::string> profiles;
				if (!ReadTexts(arguments, "files", files, failure) ||
					!ReadTexts(arguments, "profiles", profiles, failure))
					return nullptr;
				for (const char *flag : {"everything", "mesh_lods"})
					if (arguments.contains(flag) && !arguments[flag].is_boolean()) {
						failure = std::string(flag) + " is true or false";
						return nullptr;
					}
				request.Files.assign(files.begin(), files.end());
				request.Everything = arguments.value("everything", false);
				request.MeshLods = arguments.value("mesh_lods", request.MeshLods);
				if (request.Files.empty() && !request.Everything) {
					failure = "name files to import, or set everything";
					return nullptr;
				}
				if (arguments.contains("profiles")) {
					request.Profiles.clear();
					for (const std::string &word : profiles) {
						const auto profile = engine::assets::DeliveryProfileOf(word);
						if (!profile || *profile == engine::assets::DeliveryProfile::Base) {
							failure = "'" + word + "' is not desktop, mobile or vr";
							return nullptr;
						}
						request.Profiles.push_back(*profile);
					}
				}
				return json{{"ticket", imports.Start(std::move(request))}};
			},
		});
		tools.push_back({
			"asset_import_status",
			"How the running asset import is going and how one ended: the counts, the assets it gave, and "
			"every finding with its file, the thing inside it and the reason.",
			[] {
				return json{
					{"type", "object"},
					{"properties",
					 json{
						 {"ticket",
						  json{
							  {"type", "integer"},
							  {"description", "From asset_import. Defaults to the last one that ended."}
						  }},
					 }},
					{"additionalProperties", false},
				};
			},
			[&imports](const json &arguments, std::string &failure) -> json {
				json out{{"busy", imports.Busy()}};
				if (imports.Busy()) {
					const AssetImportProgress now = imports.Progress();
					out["running"] = json{
						{"ticket", now.Ticket},
						{"state", Describe(now.Stage)},
						{"done", now.Done},
						{"total", now.Total},
						{"source", now.Source},
						{"queued", now.Queued},
					};
				}
				const AssetImportResult *result = imports.Last();
				if (arguments.contains("ticket")) {
					if (!arguments["ticket"].is_number_unsigned() ||
						arguments["ticket"].get<uint64_t>() > imports.Newest()) {
						failure = "no import has that ticket";
						return nullptr;
					}
					result = imports.Find(arguments["ticket"].get<uint64_t>());
				}
				if (result != nullptr) out["result"] = Shown(*result);
				return out;
			},
		});
		tools.push_back({
			"asset_import_cancel",
			"Stops the running asset import and forgets the waiting ones. Assets already written stay.",
			[] { return json{{"type", "object"}, {"additionalProperties", false}}; },
			[&imports](const json &, std::string &) -> json {
				const bool busy = imports.Busy();
				imports.Cancel();
				return json{{"cancelled", busy}};
			},
		});
		return tools;
	}
}

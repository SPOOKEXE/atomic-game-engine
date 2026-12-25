#include <engine/assets/LocalStore.hpp>
#include <engine/core/Log.hpp>

#include <assetc/Bake.hpp>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_map>

namespace assetc {

	std::string Describe(const Note &note) {
		std::string out = engine::bake::Describe(note.Severity);
		for (const std::string *part : {&note.File, &note.Node, &note.Reason}) {
			if (part->empty()) continue;
			out += ": ";
			out += *part;
		}
		return out;
	}

	std::string ReportJson(const Report &report) {
		// Ordered, so two reports of one run compare as text.
		nlohmann::ordered_json out;
		out["cooked"] = report.Cooked;
		out["reused"] = report.Reused;
		out["written"] = report.Written;
		out["unchanged"] = report.Unchanged;
		out["removed"] = report.Removed;
		out["failures"] = report.Failures;
		out["refused"] = report.Refused;
		out["cancelled"] = report.Cancelled;
		out["sourceBytes"] = report.SourceBytes;
		out["outputBytes"] = report.OutputBytes;
		out["assets"] = nlohmann::ordered_json::array();
		for (const Baked &row : report.Assets) {
			nlohmann::ordered_json asset;
			asset["source"] = row.Source;
			asset["output"] = row.Output;
			asset["kind"] = engine::assets::Describe(row.Kind);
			asset["profile"] = engine::assets::Describe(row.Profile);
			asset["bytes"] = row.Bytes;
			if (!row.Failure.empty()) asset["failure"] = row.Failure;
			out["assets"].push_back(std::move(asset));
		}
		out["notes"] = nlohmann::ordered_json::array();
		for (const Note &note : report.Notes) {
			nlohmann::ordered_json entry;
			entry["severity"] = engine::bake::Describe(note.Severity);
			entry["file"] = note.File;
			entry["node"] = note.Node;
			entry["reason"] = note.Reason;
			out["notes"].push_back(std::move(entry));
		}
		// A name from a file is any bytes, and a report must still be JSON.
		return out.dump(2, ' ', false, nlohmann::ordered_json::error_handler_t::replace) + "\n";
	}

	void NameImportedFiles(Report &report, const engine::assets::LocalPaths &paths) {
		if (report.Notes.empty()) return;
		// The last import of a file wins, as it does for the resolver.
		std::unordered_map<std::string, std::string> authored;
		for (engine::assets::LogEntry &entry : engine::assets::ReadLog(paths))
			if (!entry.Hash.empty() && !entry.Subject.empty())
				authored[std::move(entry.Hash)] = std::move(entry.Subject);
		for (Note &note : report.Notes)
			if (const auto known = authored.find(std::filesystem::path(note.File).stem().string());
				known != authored.end())
				note.File = known->second;
	}

	void LogNotes(const Report &report) {
		for (const Note &note : report.Notes) {
			switch (note.Severity) {
			case engine::bake::ImportSeverity::Info:
				ENGINE_INFO("bake: {}", Describe(note));
				break;
			case engine::bake::ImportSeverity::Warning:
				ENGINE_WARN("bake: {}", Describe(note));
				break;
			case engine::bake::ImportSeverity::Error:
				ENGINE_ERROR("bake: {}", Describe(note));
				break;
			}
		}
	}
}

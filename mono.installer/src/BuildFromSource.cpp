#include <installer/BuildFromSource.hpp>

#include <installer/Archives.hpp>
#include <installer/Catalogue.hpp>

#include <engine/parallel/Process.hpp>

#include <nlohmann/json.hpp>

#include <fstream>
#include <system_error>

namespace installer {
	namespace {

		bool Run(const CommandRunner &run, const std::filesystem::path &program,
				 const std::vector<std::string> &arguments, const std::filesystem::path &workingDirectory,
				 const std::string &step, std::string &error) {
			if (!run(program, arguments, workingDirectory, error)) {
				error = step + " failed: " + error;
				return false;
			}
			return true;
		}

		// `atomic-<id>-<version>-<platform>.<ext>` -> the component id, or
		// nothing when the name is not a component archive.
		std::string ComponentIdFromArchive(const std::string &name, const std::string &version,
										   const std::string &platform) {
			const std::string prefix = "atomic-";
			const std::string suffix = "-" + version + "-" + platform + ".";
			if (!name.starts_with(prefix) || name.find(suffix) == std::string::npos) return {};
			const std::string middle = name.substr(prefix.size(), name.find(suffix) - prefix.size());
			if (middle.empty() || Find(middle) == nullptr) return {};
			return middle;
		}

	} // namespace

	std::string CloneUrl(const std::string &repo) {
		return "https://github.com/" + repo + ".git";
	}

	std::string BranchesUrl(const std::string &repo) {
		return "https://api.github.com/repos/" + repo + "/branches?per_page=100";
	}

	std::string LatestCommitUrl(const std::string &repo, const std::string &branch) {
		return "https://api.github.com/repos/" + repo + "/commits/" + branch;
	}

	bool ListBranches(const std::string &repo, const TextFetcher &fetch, std::vector<std::string> &branches,
					  std::string &error) {
		std::string body;
		if (!fetch(BranchesUrl(repo), body, error)) return false;
		try {
			const nlohmann::json document = nlohmann::json::parse(body);
			if (!document.is_array()) {
				error = "branch list from " + repo + " is not an array";
				return false;
			}
			branches.clear();
			for (const nlohmann::json &entry : document) {
				if (entry.is_object() && entry.contains("name") && entry["name"].is_string()) {
					branches.push_back(entry["name"].get<std::string>());
				}
			}
		} catch (const std::exception &exception) {
			error = std::string("cannot parse branch list: ") + exception.what();
			return false;
		}
		return !branches.empty();
	}

	bool LatestCommit(const std::string &repo, const std::string &branch, const TextFetcher &fetch,
					  std::string &sha, std::string &error) {
		std::string body;
		if (!fetch(LatestCommitUrl(repo, branch), body, error)) return false;
		try {
			const nlohmann::json document = nlohmann::json::parse(body);
			if (!document.is_object() || !document.contains("sha") || !document["sha"].is_string()) {
				error = "latest commit for '" + branch + "' has no sha";
				return false;
			}
			sha = document["sha"].get<std::string>();
		} catch (const std::exception &exception) {
			error = std::string("cannot parse latest commit: ") + exception.what();
			return false;
		}
		return !sha.empty();
	}

	CommandRunner MakeProcessRunner() {
		return [](const std::filesystem::path &program, const std::vector<std::string> &arguments,
				  const std::filesystem::path &workingDirectory, std::string &error) {
			engine::parallel::Process child;
			if (!child.Start(program, arguments, workingDirectory)) {
				error = "cannot start " + program.string();
				return false;
			}
			const engine::parallel::ProcessStatus status = child.Wait();
			if (status.Faulted()) {
				error = program.string() + " exited " + std::to_string(status.Code);
				return false;
			}
			return true;
		};
	}

	bool BuildFromSource(const BuildRequest &request, const CommandRunner &run, std::string &error) {
		std::error_code ignored;
		if (std::filesystem::exists(request.SourceDir) && !std::filesystem::is_empty(request.SourceDir, ignored)) {
			error = "source directory " + request.SourceDir.string() + " is not empty";
			return false;
		}
		std::filesystem::create_directories(request.OutputDir, ignored);

		std::vector<std::string> clone = {"clone", "--single-branch"};
		if (!request.Branch.empty()) {
			clone.push_back("--branch");
			clone.push_back(request.Branch);
		}
		clone.push_back(CloneUrl(request.Repo));
		clone.push_back(request.SourceDir.string());
		if (!Run(run, "git", clone, request.SourceDir.parent_path(), "clone", error)) return false;

		if (!request.Commit.empty()) {
			if (!Run(run, "git", {"checkout", request.Commit}, request.SourceDir, "checkout", error)) return false;
		}

		if (!Run(run, "cmake", {"--preset", "release"}, request.SourceDir, "configure", error)) return false;

		std::vector<std::string> build = {"--build", "--preset", "release", "--target"};
		for (const std::string &target : request.Targets) build.push_back(target);
		if (!Run(run, "cmake", build, request.SourceDir, "build", error)) return false;

		std::string version;
		if (!ReadVersion(request.SourceDir, version, error)) return false;

		const std::filesystem::path buildDir = request.SourceDir / ".cache" / "build" / "release";
		const std::filesystem::path packager = request.SourceDir / "scripts" / "package-components.sh";
		if (!Run(run, packager,
				 {buildDir.string(), version, request.Platform, request.OutputDir.string()},
				 request.SourceDir, "package", error)) {
			return false;
		}
		return true;
	}

	bool ReadVersion(const std::filesystem::path &checkout, std::string &version, std::string &error) {
		std::ifstream input(checkout / "VERSION");
		if (!input) {
			error = "no VERSION file in " + checkout.string();
			return false;
		}
		std::string line;
		std::getline(input, line);
		while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ' ||
								 line.back() == '\t')) {
			line.pop_back();
		}
		if (line.empty()) {
			error = "VERSION file in " + checkout.string() + " is empty";
			return false;
		}
		version = line;
		return true;
	}

	bool ManifestFromLocalArchives(const std::filesystem::path &directory, const std::string &version,
								   const std::string &platform, Manifest &manifest, std::string &error) {
		std::error_code ignored;
		if (!std::filesystem::is_directory(directory, ignored)) {
			error = "no built archives in " + directory.string();
			return false;
		}
		manifest = Manifest{};
		manifest.Version = version;
		manifest.Platform = platform;
		manifest.ReleaseTag = "source";
		std::vector<std::string> names;
		for (const std::filesystem::directory_entry &entry :
			 std::filesystem::directory_iterator(directory, ignored)) {
			if (!entry.is_regular_file()) continue;
			const std::string name = entry.path().filename().string();
			if (!name.ends_with(".sha256")) names.push_back(name);
		}
		std::sort(names.begin(), names.end());
		for (const std::string &name : names) {
			const std::string id = ComponentIdFromArchive(name, version, platform);
			if (id.empty()) continue;
			std::string digest;
			if (!Sha256File(directory / name, digest, error)) return false;
			ManifestComponent component;
			component.Id = id;
			component.Archive = name;
			component.Url = name;
			component.Sha256 = digest;
			component.Size = static_cast<uint64_t>(std::filesystem::file_size(directory / name, ignored));
			manifest.Components.push_back(std::move(component));
		}
		if (manifest.Components.empty()) {
			error = "no component archives for " + version + " / " + platform + " in " + directory.string();
			return false;
		}
		return true;
	}

	Downloader MakeLocalDownloader(const std::filesystem::path &directory) {
		return [directory](const std::string &url, const std::filesystem::path &dest, std::string &error) {
			const std::string name = url.substr(url.find_last_of('/') + 1);
			std::error_code ignored;
			std::filesystem::create_directories(dest.parent_path(), ignored);
			std::filesystem::copy_file(directory / name, dest, std::filesystem::copy_options::overwrite_existing,
									   ignored);
			if (ignored) {
				error = "cannot copy built archive " + name + ": " + ignored.message();
				return false;
			}
			return true;
		};
	}
}

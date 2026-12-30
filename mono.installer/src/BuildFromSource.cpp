#include <installer/BuildFromSource.hpp>

#include <installer/Archives.hpp>
#include <installer/Catalogue.hpp>

#include <engine/parallel/Process.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <system_error>

#if defined(_WIN32)
#	include <windows.h>
#endif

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

		// The CMake targets some components are made of. `runtime` is an archive
		// of two programs rather than a program.
		std::vector<std::string> TargetsOf(const std::vector<std::string> &components) {
			std::vector<std::string> targets;
			const auto add = [&targets](const std::string &target) {
				if (std::find(targets.begin(), targets.end(), target) == targets.end()) targets.push_back(target);
			};
			for (const std::string &component : components) {
				if (component == "runtime") {
					add("client");
					add("launcher");
				} else {
					add(component);
				}
			}
			return targets;
		}

		// Where a bare program name is on `PATH`. `CreateProcessW` does not look
		// there when it is told which program to run, and `execvp` does.
		std::filesystem::path Located(const std::filesystem::path &program) {
#if defined(_WIN32)
			if (!program.has_parent_path()) {
				wchar_t found[32768];
				const DWORD capacity = static_cast<DWORD>(std::size(found));
				const DWORD length =
					SearchPathW(nullptr, program.c_str(), L".exe", capacity, found, nullptr);
				if (length > 0 && length < capacity) return std::filesystem::path(found);
			}
#endif
			return program;
		}

	} // namespace

	std::string CloneUrl(const std::string &repo) {
		return "https://github.com/" + repo + ".git";
	}

	std::string BranchesUrl(const std::string &repo) {
		return "https://api.github.com/repos/" + repo + "/branches?per_page=100";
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

	CommandRunner MakeProcessRunner() {
		return [](const std::filesystem::path &program, const std::vector<std::string> &arguments,
				  const std::filesystem::path &workingDirectory, std::string &error) {
			engine::parallel::Process child;
			if (!child.Start(Located(program), arguments, workingDirectory)) {
				error = "cannot start " + program.string() + " - is it installed and on PATH?";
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

		// What `just setup` does. A clone holds no vendored source, and shaderc
		// pins its own dependencies outside git submodules.
		const bool windows = request.Platform.starts_with("windows");
		if (!Run(run, "git", {"submodule", "update", "--init", "--recursive", "--depth", "1"}, request.SourceDir,
				 "fetch vendored sources", error)) {
			return false;
		}
		if (!Run(run, windows ? "python" : "python3", {"mono.vendor/shaderc/utils/git-sync-deps"}, request.SourceDir,
				 "fetch shader compiler sources", error)) {
			return false;
		}
		if (request.Platform.starts_with("macos") &&
			!Run(run, "bash", {"scripts/toolchain/fetch-moltenvk.sh"}, request.SourceDir, "fetch MoltenVK", error)) {
			return false;
		}

		const std::vector<std::string> targets = TargetsOf(request.Targets);
		if (windows) {
			std::string command = "set PRESET=release&& call scripts\\build-windows.bat";
			for (const std::string &target : targets) command += " " + target;
			if (!Run(run, "cmd", {"/d", "/c", command}, request.SourceDir, "build", error)) return false;
		} else {
			if (!Run(run, "cmake", {"--preset", "release"}, request.SourceDir, "configure", error)) return false;
			std::vector<std::string> build = {"--build", "--preset", "release", "--target"};
			build.insert(build.end(), targets.begin(), targets.end());
			if (!Run(run, "cmake", build, request.SourceDir, "build", error)) return false;
		}

		std::string version;
		if (!ReadVersion(request.SourceDir, version, error)) return false;

		const std::filesystem::path buildDir = request.SourceDir / ".cache" / "build" / "release";
		// Through a git alias, because git is the one program here that always
		// knows where a bash is: on Windows the one it ships is not on PATH.
		std::vector<std::string> package = {"-c", "alias.atomic-package=!bash scripts/release/package-components.sh",
											"atomic-package", buildDir.generic_string(), version, request.Platform,
											request.OutputDir.generic_string()};
		package.insert(package.end(), request.Targets.begin(), request.Targets.end());
		return Run(run, "git", package, request.SourceDir, "package", error);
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

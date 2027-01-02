#include <engine/parallel/Process.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <installer/Archives.hpp>
#include <installer/BuildFromSource.hpp>
#include <installer/Catalogue.hpp>
#include <installer/Download.hpp>
#include <iterator>
#include <nlohmann/json.hpp>
#include <sstream>
#include <system_error>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace installer {
	namespace {

		bool
		Run(const CommandRunner &run,
			const std::filesystem::path &program,
			const std::vector<std::string> &arguments,
			const std::filesystem::path &workingDirectory,
			const std::string &step,
			std::string &error) {
			if (!run(program, arguments, workingDirectory, error)) {
				if (error != CANCELLED) error = step + " failed: " + error;
				return false;
			}
			return true;
		}

		// `atomic-<id>-<version>-<platform>.<ext>` -> the component id, or
		// nothing when the name is not a component archive.
		std::string ComponentIdFromArchive(
			const std::string &name, const std::string &version, const std::string &platform
		) {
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
				if (std::find(targets.begin(), targets.end(), target) == targets.end())
					targets.push_back(target);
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

		// Where a bare program name is on `PATH`. Neither `CreateProcessW` nor
		// `posix_spawn` looks there when it is told which program to run.
		std::filesystem::path Located(const std::filesystem::path &program) {
			if (program.has_parent_path()) return program;
#if defined(_WIN32)
			wchar_t found[32768];
			const DWORD capacity = static_cast<DWORD>(std::size(found));
			const DWORD length = SearchPathW(nullptr, program.c_str(), L".exe", capacity, found, nullptr);
			return length > 0 && length < capacity ? std::filesystem::path(found) : std::filesystem::path();
#else
			// arch-waiver environment-read: where the user's programs are
			const char *value = std::getenv("PATH");
			std::istringstream folders(value == nullptr ? "/usr/local/bin:/usr/bin:/bin" : value);
			std::string folder;
			while (std::getline(folders, folder, ':')) {
				std::filesystem::path candidate =
					std::filesystem::path(folder.empty() ? "." : folder) / program;
				std::error_code ignored;
				if (std::filesystem::is_regular_file(candidate, ignored) &&
					access(candidate.c_str(), X_OK) == 0) {
					return std::filesystem::absolute(candidate, ignored);
				}
			}
			return {};
#endif
		}

#if !defined(_WIN32)
		// Runs the rest of its arguments in a process group of their own, output to
		// the file in `$0`. Stopping this shell stops that group: a build is a tree
		// of processes, and the one that was started is only its root.
		constexpr const char *GROUP_SCRIPT = "export GIT_TERMINAL_PROMPT=0\n"
											 "set -m\n"
											 "\"$@\" >>\"$0\" 2>&1 </dev/null &\n"
											 "child=$!\n"
											 "trap 'kill -TERM -$child 2>/dev/null' TERM INT\n"
											 "wait $child; code=$?\n"
											 "trap '' TERM INT\n"
											 "wait $child 2>/dev/null\n"
											 "exit $code\n";
#endif

		// The last line with words in it among the last few kilobytes of a file.
		std::string LastLine(const std::filesystem::path &path) {
			std::ifstream in(path, std::ios::binary | std::ios::ate);
			if (!in) return {};
			const std::streamoff size = in.tellg();
			in.seekg(std::max<std::streamoff>(0, size - 4096));
			std::string line;
			std::string last;
			while (std::getline(in, line)) {
				// Progress that rewrites its own line keeps only what shows.
				while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
					line.pop_back();
				line.erase(0, line.rfind('\r') + 1);
				if (!line.empty()) last = line;
			}
			return last;
		}

	} // namespace

	std::string CloneUrl(const std::string &repo) {
		return "https://github.com/" + repo + ".git";
	}

	std::string BranchesUrl(const std::string &repo) {
		return "https://api.github.com/repos/" + repo + "/branches?per_page=100";
	}

	bool ListBranches(
		const std::string &repo,
		const TextFetcher &fetch,
		std::vector<std::string> &branches,
		std::string &error
	) {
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
		if (branches.empty()) error = repo + " has no branches";
		return !branches.empty();
	}

	CommandRunner MakeProcessRunner(RunnerSettings settings) {
		return [settings](
				   const std::filesystem::path &program,
				   const std::vector<std::string> &arguments,
				   const std::filesystem::path &workingDirectory,
				   std::string &error
			   ) {
			const std::filesystem::path located = Located(program);
			if (located.empty()) {
				error = "cannot find " + program.string() + ". Is it installed and on PATH?";
				return false;
			}
			std::error_code ignored;
			std::filesystem::create_directories(workingDirectory, ignored);
			engine::parallel::Process child;
#if defined(_WIN32)
			const bool started = child.Start(located, arguments, workingDirectory);
#else
			const std::filesystem::path shell = Located("bash");
			if (shell.empty()) {
				error = "cannot find bash. Is it installed and on PATH?";
				return false;
			}
			const std::string log = settings.Log.empty() ? "/dev/stderr" : settings.Log.string();
			std::vector<std::string> wrapped = {"-c", GROUP_SCRIPT, log, located.string()};
			wrapped.insert(wrapped.end(), arguments.begin(), arguments.end());
			if (!settings.Log.empty()) {
				std::filesystem::create_directories(settings.Log.parent_path(), ignored);
				std::ofstream(settings.Log, std::ios::app)
					<< "\n"
					<< program.string() << " " << arguments.front() << "\n";
			}
			const bool started = child.Start(shell, wrapped, workingDirectory);
#endif
			if (!started) {
				error = "cannot start " + located.string();
				return false;
			}
			engine::parallel::ProcessStatus status = child.Poll();
			for (int tick = 0; status.Alive(); ++tick) {
				if (settings.Cancelled && settings.Cancelled()) {
#if defined(_WIN32)
					engine::parallel::Process stopper;
					if (stopper.Start(
							Located("taskkill"), {"/T", "/F", "/PID", std::to_string(child.Id())}
						)) {
						stopper.Wait();
					}
#endif
					child.RequestStop();
					child.Wait();
					error = CANCELLED;
					return false;
				}
				if (settings.Line && !settings.Log.empty() && tick % 10 == 0)
					settings.Line(LastLine(settings.Log));
				std::this_thread::sleep_for(std::chrono::milliseconds(50));
				status = child.Poll();
			}
			if (status.Faulted()) {
				error = program.string() + " ended with code " + std::to_string(status.Code);
				if (const std::string line = LastLine(settings.Log); !line.empty()) {
					error += ": " + line + "\nEverything it said is in " + settings.Log.string();
				}
				return false;
			}
			return true;
		};
	}

	bool BuildFromSource(const BuildRequest &request, const CommandRunner &run, std::string &error) {
		std::error_code ignored;
		const bool isClone = std::filesystem::exists(request.SourceDir / ".git");
		if (!isClone && std::filesystem::exists(request.SourceDir) &&
			!std::filesystem::is_empty(request.SourceDir, ignored)) {
			error = "source directory " + request.SourceDir.string() + " holds something else";
			return false;
		}
		std::filesystem::create_directories(request.OutputDir, ignored);

		if (!isClone) {
			// Old file contents are fetched only when they are looked at.
			std::vector<std::string> clone = {"clone", "--progress", "--filter=blob:none"};
			if (!request.Branch.empty()) {
				clone.push_back("--branch");
				clone.push_back(request.Branch);
			}
			clone.push_back(CloneUrl(request.Repo));
			clone.push_back(request.SourceDir.string());
			if (!Run(run, "git", clone, request.SourceDir.parent_path(), "clone", error)) return false;
		}
		std::string wanted = request.Commit;
		if (isClone) {
			// The folder may hold another repository's clone from an earlier build.
			if (!Run(
					run,
					"git",
					{"remote", "set-url", "origin", CloneUrl(request.Repo)},
					request.SourceDir,
					"fetch",
					error
				) ||
				!Run(run, "git", {"fetch", "--progress", "origin"}, request.SourceDir, "fetch", error)) {
				return false;
			}
			if (wanted.empty()) wanted = "origin/" + (request.Branch.empty() ? "HEAD" : request.Branch);
		}
		// Git itself refuses to walk over changed files.
		if (!wanted.empty() &&
			!Run(run, "git", {"checkout", "--detach", wanted}, request.SourceDir, "checkout", error)) {
			return false;
		}

		// What `just setup` does. A clone holds no vendored source, and shaderc
		// pins its own dependencies outside git submodules.
		const bool windows = request.Platform.starts_with("windows");
		if (!Run(
				run,
				"git",
				{"submodule", "update", "--progress", "--init", "--recursive", "--depth", "1"},
				request.SourceDir,
				"fetch vendored sources",
				error
			)) {
			return false;
		}
		if (!Run(
				run,
				windows ? "python" : "python3",
				{"mono.vendor/shaderc/utils/git-sync-deps"},
				request.SourceDir,
				"fetch shader compiler sources",
				error
			)) {
			return false;
		}
		if (request.Platform.starts_with("macos") && !Run(
														 run,
														 "bash",
														 {"scripts/toolchain/fetch-moltenvk.sh"},
														 request.SourceDir,
														 "fetch MoltenVK",
														 error
													 )) {
			return false;
		}

		const std::vector<std::string> targets = TargetsOf(request.Targets);
		if (windows) {
			std::string command = "set PRESET=release&& call scripts\\build-windows.bat";
			for (const std::string &target : targets)
				command += " " + target;
			if (!Run(run, "cmd", {"/d", "/c", command}, request.SourceDir, "build", error)) return false;
		} else {
			if (!Run(run, "cmake", {"--preset", "release"}, request.SourceDir, "configure", error))
				return false;
			std::vector<std::string> build = {"--build", "--preset", "release", "--target"};
			build.insert(build.end(), targets.begin(), targets.end());
			if (!Run(run, "cmake", build, request.SourceDir, "build", error)) return false;
		}

		std::string version;
		if (!ReadVersion(request.SourceDir, version, error)) return false;

		const std::filesystem::path buildDir = request.SourceDir / ".cache" / "build" / "release";
		// Through a git alias, because git is the one program here that always
		// knows where a bash is: on Windows the one it ships is not on PATH.
		std::vector<std::string> package = {
			"-c",
			"alias.atomic-package=!bash scripts/release/package-components.sh",
			"atomic-package",
			buildDir.generic_string(),
			version,
			request.Platform,
			request.OutputDir.generic_string()
		};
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
		while (!line.empty() &&
			   (line.back() == '\r' || line.back() == '\n' || line.back() == ' ' || line.back() == '\t')) {
			line.pop_back();
		}
		if (line.empty()) {
			error = "VERSION file in " + checkout.string() + " is empty";
			return false;
		}
		version = line;
		return true;
	}

	bool ManifestFromLocalArchives(
		const std::filesystem::path &directory,
		const std::string &version,
		const std::string &platform,
		Manifest &manifest,
		std::string &error
	) {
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
			std::filesystem::copy_file(
				directory / name, dest, std::filesystem::copy_options::overwrite_existing, ignored
			);
			if (ignored) {
				error = "cannot copy built archive " + name + ": " + ignored.message();
				return false;
			}
			return true;
		};
	}
}

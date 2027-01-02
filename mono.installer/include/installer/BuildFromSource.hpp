#pragma once

// Build the release files from a checkout, instead of downloading them.
//
// The window's other tab fetches published archives; this one clones the
// repository at a chosen branch (and an optional commit, latest by default),
// fetches its vendored sources, configures the `release` preset, builds the component targets, and runs
// `scripts/release/package-components.sh` so the install root ends up with the same
// per-component archives a release would publish. From there it reuses the
// ordinary install path: a manifest synthesised from the local archives and
// a downloader that copies them, so the state file records a source build
// exactly like a downloaded one.
//
// The network and the child processes are injected. Branch lookups go through the GitHub API with a
// `TextFetcher`, and the clone, configure, build and packaging steps run through a `CommandRunner`, so the
// whole flow is testable without touching a network or a compiler.
//
// @tier L13 · client
// @since v0.29

#include <filesystem>
#include <functional>
#include <installer/Installer.hpp>
#include <installer/Releases.hpp>
#include <string>
#include <vector>

namespace installer {

	// Run one command and wait for it. Returns false and fills `error` when
	// the program could not be started or exited non-zero.
	using CommandRunner = std::function<bool(
		const std::filesystem::path &program,
		const std::vector<std::string> &arguments,
		const std::filesystem::path &workingDirectory,
		std::string &error
	)>;

	// The clone URL for a `owner/name` repository.
	std::string CloneUrl(const std::string &repo);

	// The GitHub API URL listing a repository's branches.
	std::string BranchesUrl(const std::string &repo);

	// Lists a repository's branch names through the GitHub API.
	bool ListBranches(
		const std::string &repo,
		const TextFetcher &fetch,
		std::vector<std::string> &branches,
		std::string &error
	);

	// What a command runner tells its owner, and how its owner ends it. Any of
	// them may be empty.
	struct RunnerSettings {
		// Where the commands' output is collected. On Windows it is not, and each
		// command opens its own console instead.
		std::filesystem::path Log;

		// Called about twice a second with the last line of the log.
		std::function<void(const std::string &line)> Line;

		// Whether to stop now. Everything the command started is stopped with it.
		std::function<bool()> Cancelled;
	};

	// A command runner over `engine::parallel::Process`. A bare program name is
	// looked for on `PATH`.
	CommandRunner MakeProcessRunner(RunnerSettings settings);

	// One source build.
	struct BuildRequest {
		// `owner/name` on GitHub.
		std::string Repo;

		// The branch to clone. Empty means the repository's default branch.
		std::string Branch;

		// A commit hash to check out after cloning. Empty means the latest
		// commit on the branch.
		std::string Commit;

		// Where the repository is cloned. A clone that is there already is brought
		// up to date instead, so a second build is not a first one.
		std::filesystem::path SourceDir;

		// Where `package-components.sh` writes its archives.
		std::filesystem::path OutputDir;

		// The components to build and package, by catalogue id.
		std::vector<std::string> Targets;

		// The platform name the archives are labelled with.
		std::string Platform;
	};

	// Clones, fetches the vendored sources, configures, builds and packages.
	// Returns false and fills `error` at the first step that fails; nothing is
	// installed here, only archives are produced in `OutputDir`.
	//
	// `request.Platform` picks the commands: a `windows-` one builds through
	// `scripts/build-windows.bat`, which finds the compiler.
	bool BuildFromSource(const BuildRequest &request, const CommandRunner &run, std::string &error);

	// The version a checkout builds, read from its `VERSION` file.
	bool ReadVersion(const std::filesystem::path &checkout, std::string &version, std::string &error);

	// Synthesises a manifest from the archives `package-components.sh`
	// wrote into `directory`, computing each digest from the file itself.
	// Only catalogue components are listed; the installer archive itself is
	// not offered, matching the published manifest.
	bool ManifestFromLocalArchives(
		const std::filesystem::path &directory,
		const std::string &version,
		const std::string &platform,
		Manifest &manifest,
		std::string &error
	);

	// A downloader that copies `directory/<filename>` to the destination,
	// for manifest entries whose `Url` is just an archive file name.
	Downloader MakeLocalDownloader(const std::filesystem::path &directory);
}

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <installer/BuildFromSource.hpp>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("installer.build-from-source")

using namespace installer;

namespace {
	namespace fs = std::filesystem;

	fs::path Scratch(const std::string &name) {
		const fs::path dir = fs::temp_directory_path() / ("atomic-installer-source-" + name);
		fs::remove_all(dir);
		fs::create_directories(dir);
		return dir;
	}

	struct Call {
		fs::path Program;
		std::vector<std::string> Arguments;
		fs::path WorkingDirectory;
	};

	// Records every command. The clone writes a VERSION file into the checkout.
	CommandRunner Recording(std::vector<Call> &calls, const std::string &version = "0.29.0") {
		return [version, &calls](
				   const fs::path &program,
				   const std::vector<std::string> &arguments,
				   const fs::path &workingDirectory,
				   std::string &
			   ) {
			calls.push_back({program, arguments, workingDirectory});
			if (program == "git" && arguments[0] == "clone") {
				const fs::path checkout = arguments.back();
				fs::create_directories(checkout);
				std::ofstream out(checkout / "VERSION");
				out << version << "\n";
			}
			return true;
		};
	}
} // namespace

TEST_CASE("urls name the repository and its branches", "[installer]") {
	CHECK(CloneUrl("SPOOKEXE/atomic-game-engine") == "https://github.com/SPOOKEXE/atomic-game-engine.git");
	CHECK(BranchesUrl("a/b") == "https://api.github.com/repos/a/b/branches?per_page=100");
}

TEST_CASE("branches come from the api, and a bad answer is refused", "[installer]") {
	std::vector<std::string> branches;
	std::string error;
	const TextFetcher fetch = [](const std::string &, std::string &body, std::string &) {
		body = R"([{"name": "main"}, {"name": "v0.28.0"}, {"name": "feature/x"}])";
		return true;
	};
	REQUIRE(ListBranches("a/b", fetch, branches, error));
	REQUIRE(branches.size() == 3);
	CHECK(branches[0] == "main");
	CHECK(branches[2] == "feature/x");

	const TextFetcher broken = [](const std::string &, std::string &body, std::string &) {
		body = "not json";
		return true;
	};
	CHECK_FALSE(ListBranches("a/b", broken, branches, error));
	CHECK_FALSE(error.empty());
}

TEST_CASE("a source build clones, fetches vendors, builds and packages the selection", "[installer]") {
	const fs::path dir = Scratch("order");
	BuildRequest request;
	request.Repo = "a/b";
	request.Branch = "main";
	request.SourceDir = dir / "source";
	request.OutputDir = dir / "output";
	// `runtime` is an archive of two programs, and one of them is asked for twice.
	request.Targets = {"runtime", "client", "server"};
	using Arguments = std::vector<std::string>;
	const std::string build = (dir / "source" / ".cache" / "build" / "release").generic_string();
	const auto package = [&](const std::string &platform) {
		return Arguments{
			"-c",
			"alias.atomic-package=!bash scripts/release/package-components.sh",
			"atomic-package",
			build,
			"0.29.0",
			platform,
			(dir / "output").generic_string(),
			"runtime",
			"client",
			"server"
		};
	};
	std::string error;

	std::vector<Call> calls;
	request.Platform = "linux-x86_64";
	REQUIRE(BuildFromSource(request, Recording(calls), error));
	REQUIRE(calls.size() == 6);
	CHECK(calls[0].Program == "git");
	CHECK(
		calls[0].Arguments == Arguments{
								  "clone",
								  "--progress",
								  "--filter=blob:none",
								  "--branch",
								  "main",
								  "https://github.com/a/b.git",
								  (dir / "source").string()
							  }
	);
	CHECK(calls[1].Program == "git");
	CHECK(
		calls[1].Arguments ==
		Arguments{"submodule", "update", "--progress", "--init", "--recursive", "--depth", "1"}
	);
	CHECK(calls[1].WorkingDirectory == dir / "source");
	CHECK(calls[2].Program == "python3");
	CHECK(calls[2].Arguments == Arguments{"mono.vendor/shaderc/utils/git-sync-deps"});
	CHECK(calls[3].Program == "cmake");
	CHECK(calls[3].Arguments == Arguments{"--preset", "release"});
	CHECK(calls[4].Program == "cmake");
	CHECK(
		calls[4].Arguments ==
		Arguments{"--build", "--preset", "release", "--target", "client", "launcher", "server"}
	);
	CHECK(calls[5].Program == "git");
	CHECK(calls[5].Arguments == package("linux-x86_64"));

	// Windows builds through the script that finds the compiler.
	fs::remove_all(dir / "source");
	calls.clear();
	request.Platform = "windows-x86_64";
	REQUIRE(BuildFromSource(request, Recording(calls), error));
	REQUIRE(calls.size() == 5);
	CHECK(calls[2].Program == "python");
	CHECK(calls[3].Program == "cmd");
	CHECK(
		calls[3].Arguments ==
		Arguments{"/d", "/c", "set PRESET=release&& call scripts\\build-windows.bat client launcher server"}
	);
	CHECK(calls[4].Arguments == package("windows-x86_64"));
	fs::remove_all(dir);
}

TEST_CASE("a chosen commit is checked out, and a second build reuses the clone", "[installer]") {
	const fs::path dir = Scratch("commit");
	std::vector<Call> calls;
	BuildRequest request;
	request.Repo = "a/b";
	request.Commit = "deadbeef";
	request.SourceDir = dir / "source";
	request.OutputDir = dir / "output";
	request.Targets = {"cdn"};
	request.Platform = "linux-x86_64";
	std::string error;
	REQUIRE(BuildFromSource(request, Recording(calls), error));
	REQUIRE(calls.size() == 7);
	CHECK(
		std::find(calls[0].Arguments.begin(), calls[0].Arguments.end(), "--branch") ==
		calls[0].Arguments.end()
	);
	CHECK(calls[1].Program == "git");
	CHECK(calls[1].Arguments == std::vector<std::string>({"checkout", "--detach", "deadbeef"}));
	CHECK(calls[1].WorkingDirectory == dir / "source");

	fs::create_directories(dir / "source" / ".git");
	calls.clear();
	request.Commit.clear();
	request.Branch = "next";
	REQUIRE(BuildFromSource(request, Recording(calls), error));
	REQUIRE(calls.size() == 8);
	CHECK(
		calls[0].Arguments ==
		std::vector<std::string>({"remote", "set-url", "origin", "https://github.com/a/b.git"})
	);
	CHECK(calls[1].Arguments == std::vector<std::string>({"fetch", "--progress", "origin"}));
	CHECK(calls[2].Arguments == std::vector<std::string>({"checkout", "--detach", "origin/next"}));

	// A folder with something else in it is left alone.
	fs::remove_all(dir / "source" / ".git");
	calls.clear();
	CHECK_FALSE(BuildFromSource(request, Recording(calls), error));
	CHECK(calls.empty());
	fs::remove_all(dir);
}

TEST_CASE("the process runner finds programs on PATH, keeps their words and stops them", "[installer]") {
	const fs::path dir = Scratch("runner");
	RunnerSettings settings;
	settings.Log = dir / "build.log";
	std::string error;
	// Git is what every build starts with, and its name has no folder.
	CHECK(MakeProcessRunner(settings)("git", {"--version"}, dir, error));
	INFO(error);
	CHECK_FALSE(MakeProcessRunner(settings)("atomic-no-such-program", {"x"}, dir, error));
	CHECK(error.find("cannot find") != std::string::npos);
	CHECK_FALSE(MakeProcessRunner(settings)("git", {"no-such-command"}, dir, error));
#if !defined(_WIN32)
	CHECK(error.find("no-such-command") != std::string::npos);
	std::ifstream log(settings.Log);
	const std::string said((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>());
	CHECK(said.find("git version") != std::string::npos);

	// The whole tree ends: the grandchild would write the file otherwise.
	int asked = 0;
	settings.Cancelled = [&asked] { return ++asked > 4; };
	CHECK_FALSE(MakeProcessRunner(settings)("bash", {"-c", "(sleep 1; touch late) & wait"}, dir, error));
	CHECK(error == "Cancelled.");
	std::this_thread::sleep_for(std::chrono::milliseconds(1500));
	CHECK_FALSE(fs::exists(dir / "late"));
#endif
	fs::remove_all(dir);
}

TEST_CASE("a failed step stops the build", "[installer]") {
	const fs::path dir = Scratch("failed");
	std::vector<Call> calls;
	const CommandRunner failing = [&calls](
									  const fs::path &program,
									  const std::vector<std::string> &arguments,
									  const fs::path &workingDirectory,
									  std::string &error
								  ) {
		calls.push_back({program, arguments, workingDirectory});
		error = "boom";
		return false;
	};
	BuildRequest request;
	request.Repo = "a/b";
	request.SourceDir = dir / "source";
	request.OutputDir = dir / "output";
	request.Targets = {"client"};
	request.Platform = "linux-x86_64";
	std::string error;
	CHECK_FALSE(BuildFromSource(request, failing, error));
	CHECK(calls.size() == 1);
	CHECK(error.find("clone failed") != std::string::npos);
	fs::remove_all(dir);
}

TEST_CASE("a local manifest lists only catalogue archives and digests them", "[installer]") {
	const fs::path dir = Scratch("manifest");
	for (const char *name :
		 {"atomic-client-0.29.0-linux-x86_64.tar.gz",
		  "atomic-cdn-0.29.0-linux-x86_64.tar.gz",
		  "atomic-cdn-0.29.0-linux-x86_64.tar.gz.sha256",
		  "atomic-installer-0.29.0-linux-x86_64.tar.gz",
		  "atomic-client-0.28.0-linux-x86_64.tar.gz",
		  "notes.txt"}) {
		std::ofstream out(dir / name);
		out << "contents of " << name;
	}
	Manifest manifest;
	std::string error;
	REQUIRE(ManifestFromLocalArchives(dir, "0.29.0", "linux-x86_64", manifest, error));
	REQUIRE(manifest.Components.size() == 2);
	// Alphabetical by archive name, so cdn comes before client.
	CHECK(manifest.Components[0].Id == "cdn");
	CHECK(manifest.Components[0].Url == "atomic-cdn-0.29.0-linux-x86_64.tar.gz");
	CHECK(manifest.Components[0].Sha256.size() == 64);
	CHECK(manifest.Components[1].Id == "client");
	CHECK_FALSE(ManifestFromLocalArchives(dir, "9.9.9", "linux-x86_64", manifest, error));
	fs::remove_all(dir);
}

TEST_CASE("the local downloader copies an archive by file name", "[installer]") {
	const fs::path dir = Scratch("downloader");
	{
		std::ofstream out(dir / "atomic-cdn-0.29.0-linux-x86_64.tar.gz");
		out << "payload";
	}
	const fs::path dest = dir / "dest" / "archive.tar.gz";
	std::string error;
	REQUIRE(MakeLocalDownloader(dir)("atomic-cdn-0.29.0-linux-x86_64.tar.gz", dest, error));
	{
		std::ifstream in(dest);
		std::string text;
		std::getline(in, text);
		CHECK(text == "payload");
	}
	CHECK_FALSE(MakeLocalDownloader(dir)("missing.tar.gz", dir / "other", error));
	fs::remove_all(dir);
}

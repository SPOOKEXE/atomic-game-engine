#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <installer/BuildFromSource.hpp>

#include <filesystem>
#include <fstream>
#include <string>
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

	// Records every command. On the configure step it writes a VERSION file
	// into the checkout, the way a real clone would already have one.
	CommandRunner Recording(std::vector<Call> &calls, const std::string &version = "0.29.0") {
		return [version, &calls](const fs::path &program, const std::vector<std::string> &arguments,
								 const fs::path &workingDirectory, std::string &) {
			calls.push_back({program, arguments, workingDirectory});
			if (program == "cmake" && !arguments.empty() && arguments[0] == "--preset") {
				// The clone would already have made this directory; the fake
				// has to, so the VERSION file lands where ReadVersion looks.
				std::error_code ignored;
				fs::create_directories(workingDirectory, ignored);
				std::ofstream out(workingDirectory / "VERSION");
				out << version << "\n";
			}
			return true;
		};
	}
} // namespace

TEST_CASE("urls name the repository, its branches and its latest commit", "[installer]") {
	CHECK(CloneUrl("SPOOKEXE/atomic-game-engine") == "https://github.com/SPOOKEXE/atomic-game-engine.git");
	CHECK(BranchesUrl("a/b") == "https://api.github.com/repos/a/b/branches?per_page=100");
	CHECK(LatestCommitUrl("a/b", "main") == "https://api.github.com/repos/a/b/commits/main");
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

TEST_CASE("the latest commit resolves to its hash", "[installer]") {
	std::string sha, error;
	const TextFetcher fetch = [](const std::string &, std::string &body, std::string &) {
		body = R"({"sha": "0123456789abcdef0123456789abcdef01234567", "commit": {}})";
		return true;
	};
	REQUIRE(LatestCommit("a/b", "main", fetch, sha, error));
	CHECK(sha == "0123456789abcdef0123456789abcdef01234567");

	const TextFetcher noSha = [](const std::string &, std::string &body, std::string &) {
		body = R"({"commit": {}})";
		return true;
	};
	CHECK_FALSE(LatestCommit("a/b", "main", noSha, sha, error));
}

TEST_CASE("a source build clones, configures, builds and packages in order", "[installer]") {
	const fs::path dir = Scratch("order");
	std::vector<Call> calls;
	BuildRequest request;
	request.Repo = "a/b";
	request.Branch = "main";
	request.SourceDir = dir / "source";
	request.OutputDir = dir / "output";
	request.Targets = {"client", "server"};
	request.Platform = "linux-x86_64";
	std::string error;
	REQUIRE(BuildFromSource(request, Recording(calls), error));
	REQUIRE(calls.size() == 4);
	CHECK(calls[0].Program == "git");
	CHECK(calls[0].Arguments[0] == "clone");
	CHECK(std::find(calls[0].Arguments.begin(), calls[0].Arguments.end(), "--branch") !=
		  calls[0].Arguments.end());
	CHECK(calls[0].Arguments.back() == (dir / "source").string());
	CHECK(calls[1].Program == "cmake");
	CHECK(calls[1].Arguments == std::vector<std::string>({"--preset", "release"}));
	CHECK(calls[2].Program == "cmake");
	CHECK(calls[2].Arguments ==
		  std::vector<std::string>({"--build", "--preset", "release", "--target", "client", "server"}));
	CHECK(calls[3].Program == (dir / "source" / "scripts" / "package-components.sh"));
	CHECK(calls[3].Arguments ==
		  std::vector<std::string>(
			  {(dir / "source" / ".cache" / "build" / "release").string(), "0.29.0", "linux-x86_64",
			   (dir / "output").string()}));
	fs::remove_all(dir);
}

TEST_CASE("a chosen commit is checked out, and a branchless clone stays shallow", "[installer]") {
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
	REQUIRE(calls.size() == 5);
	CHECK(std::find(calls[0].Arguments.begin(), calls[0].Arguments.end(), "--branch") ==
		  calls[0].Arguments.end());
	CHECK(calls[1].Program == "git");
	CHECK(calls[1].Arguments == std::vector<std::string>({"checkout", "deadbeef"}));
	CHECK(calls[1].WorkingDirectory == dir / "source");
	fs::remove_all(dir);
}

TEST_CASE("a failed step stops the build", "[installer]") {
	const fs::path dir = Scratch("failed");
	std::vector<Call> calls;
	const CommandRunner failing = [&calls](const fs::path &program, const std::vector<std::string> &arguments,
										   const fs::path &workingDirectory, std::string &error) {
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
	for (const char *name : {"atomic-client-0.29.0-linux-x86_64.tar.gz",
							 "atomic-cdn-0.29.0-linux-x86_64.tar.gz", "atomic-cdn-0.29.0-linux-x86_64.tar.gz.sha256",
							 "atomic-installer-0.29.0-linux-x86_64.tar.gz", "atomic-client-0.28.0-linux-x86_64.tar.gz",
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
	std::ifstream in(dest);
	std::string text;
	std::getline(in, text);
	CHECK(text == "payload");
	CHECK_FALSE(MakeLocalDownloader(dir)("missing.tar.gz", dir / "other", error));
	fs::remove_all(dir);
}

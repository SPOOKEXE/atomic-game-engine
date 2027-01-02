#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <installer/Download.hpp>
#include <mutex>
#include <string>

TEST_SUITE_ID("installer.download")

using namespace installer;

namespace {
	namespace fs = std::filesystem;

	// A web server in memory: release downloads answer with a redirect to a
	// signed address on another host, as GitHub's do, and that host reads ranges.
	struct Server {
		std::string File;
		std::mutex Guard;
		int Redirects = 0;

		// Called for every request at the second host. Returns true to answer for it.
		std::function<bool(uint64_t first, WebAnswer &answer, bool &reached, std::string &error)> Trouble;

		Asker Ask() {
			return [this](
					   const std::string &url, const std::string &range, WebAnswer &answer, std::string &error
				   ) {
				const std::lock_guard lock(Guard);
				if (url == "https://github.test/file") {
					++Redirects;
					answer.Status = 302;
					answer.Headers["location"] = "https://assets.test/file?key=1";
					return true;
				}
				if (url != "https://assets.test/file?key=1") {
					answer.Status = 404;
					return true;
				}
				size_t first = 0;
				size_t last = File.size() - 1;
				if (!range.empty()) {
					first = std::stoull(range.substr(6));
					last = std::min<size_t>(last, std::stoull(range.substr(range.find('-') + 1)));
				}
				bool reached = true;
				if (Trouble && Trouble(first, answer, reached, error)) return reached;
				answer.Status = range.empty() ? 200 : 206;
				if (!range.empty()) {
					answer.Headers["content-range"] = "bytes " + std::to_string(first) + "-" +
													  std::to_string(last) + "/" +
													  std::to_string(File.size());
				}
				for (size_t index = first; index <= last; ++index) {
					answer.Body.push_back(static_cast<std::byte>(File[index]));
				}
				return true;
			};
		}
	};

	// More than two pieces, and not a whole number of them.
	std::string Large() {
		std::string text(20'000'003, '\0');
		for (size_t index = 0; index < text.size(); ++index)
			text[index] = static_cast<char>(index * 31 >> 7);
		return text;
	}

	std::string ReadAll(const fs::path &path) {
		std::ifstream in(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
	}

	fs::path Target(const std::string &name) {
		const fs::path path = fs::temp_directory_path() / ("atomic-installer-download-" + name) / "file";
		fs::remove_all(path.parent_path());
		return path;
	}
}

TEST_CASE("urls are taken apart, and only safe redirects are followed", "[installer]") {
	UrlParts parts;
	REQUIRE(ParseUrl("https://a.test/b/c?d=e&f=g#h", parts));
	CHECK(parts.Host == "a.test");
	CHECK(parts.Port == 443);
	CHECK(parts.Secure);
	CHECK(parts.Target == "/b/c?d=e&f=g");
	REQUIRE(ParseUrl("http://127.0.0.1:8080", parts));
	CHECK(parts.Port == 8080);
	CHECK(parts.Target == "/");
	CHECK_FALSE(ParseUrl("ftp://a.test/b", parts));
	CHECK_FALSE(ParseUrl("https:///b", parts));
	CHECK_FALSE(ParseUrl("https://a.test:x/b", parts));

	CHECK(RedirectTarget("https://a.test/b", "https://c.test/d") == "https://c.test/d");
	CHECK(RedirectTarget("https://a.test/b", "/d?e") == "https://a.test/d?e");
	CHECK(RedirectTarget("https://a.test/b", "//c.test/d") == "https://c.test/d");
	CHECK(RedirectTarget("https://a.test/b", "http://a.test/b").empty());
	CHECK(RedirectTarget("https://a.test/b", "file:///etc/passwd").empty());
	CHECK(RedirectTarget("https://a.test/b", "").empty());
}

TEST_CASE("a small answer is read through a redirect, and a bad one is explained", "[installer]") {
	Server server;
	server.File = "manifest";
	std::string body, error;
	REQUIRE(MakeTextFetcher(server.Ask())("https://github.test/file", body, error));
	CHECK(body == "manifest");
	CHECK_FALSE(MakeTextFetcher(server.Ask())("https://github.test/none", body, error));
	CHECK(error.find("404") != std::string::npos);

	const auto answering = [](int status, const std::string &name, const std::string &value) -> Asker {
		return [=](const std::string &, const std::string &, WebAnswer &answer, std::string &) {
			answer.Status = status;
			answer.Headers[name] = value;
			return true;
		};
	};
	CHECK_FALSE(MakeTextFetcher(answering(302, "location", "/again"))("https://a.test/", body, error));
	CHECK(error.find("too many times") != std::string::npos);
	CHECK_FALSE(
		MakeTextFetcher(answering(403, "x-ratelimit-remaining", "0"))("https://a.test/", body, error)
	);
	CHECK(error.find("Try again later") != std::string::npos);
}

TEST_CASE("a file arrives whole in pieces, through lost connections and expired links", "[installer]") {
	Server server;
	server.File = Large();
	int refusals = 0;
	server.Trouble = [&](uint64_t first, WebAnswer &answer, bool &reached, std::string &error) {
		if (first == 0 || refusals >= 6) return false;
		++refusals;
		if (refusals % 3 == 0) {
			reached = false;
			error = "the connection was lost";
		} else if (refusals % 3 == 1) {
			answer.Status = 403;
		} else {
			// Another piece than the one that was asked for.
			answer.Status = 206;
			answer.Headers["content-range"] = "bytes 1-2/" + std::to_string(server.File.size());
			answer.Body.resize(2);
		}
		return true;
	};
	uint64_t seen = 0;
	uint64_t total = 0;
	Transfer transfer;
	transfer.Progress = [&](uint64_t done, uint64_t size) {
		CHECK(done > seen);
		seen = done;
		total = size;
	};
	const fs::path target = Target("pieces");
	std::string error;
	REQUIRE(MakeFileFetcher(server.Ask(), transfer, 1)("https://github.test/file", target, error));
	CHECK(refusals == 6);
	CHECK(ReadAll(target) == server.File);
	CHECK(seen == server.File.size());
	CHECK(total == server.File.size());
	CHECK(server.Redirects > 1);
	fs::remove_all(target.parent_path());
}

TEST_CASE("a download that cannot work ends with the reason", "[installer]") {
	const fs::path target = Target("failures");
	std::string error;
	Server server;
	server.File = Large();

	// No such file is no reason to ask again.
	std::atomic<int> asked{0};
	const Asker missing = [&](const std::string &, const std::string &, WebAnswer &answer, std::string &) {
		++asked;
		answer.Status = 404;
		return true;
	};
	CHECK_FALSE(MakeFileFetcher(missing, {}, 1)("https://github.test/file", target, error));
	CHECK(asked == 1);
	CHECK(error.find("404") != std::string::npos);

	server.Trouble = [](uint64_t first, WebAnswer &, bool &reached, std::string &why) {
		reached = false;
		why = "the connection was lost";
		return first > 0;
	};
	CHECK_FALSE(MakeFileFetcher(server.Ask(), {}, 1)("https://github.test/file", target, error));
	CHECK(error.find("connection was lost") != std::string::npos);

	server.Trouble = nullptr;
	std::atomic<bool> stop{false};
	Transfer transfer;
	transfer.Progress = [&](uint64_t, uint64_t) { stop = true; };
	transfer.Cancelled = [&] { return stop.load(); };
	CHECK_FALSE(MakeFileFetcher(server.Ask(), transfer, 1)("https://github.test/file", target, error));
	CHECK(error == CANCELLED);
	fs::remove_all(target.parent_path());
}

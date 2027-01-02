#pragma once

// Getting things from a web server: small answers as text and large files to
// disk.
//
// GitHub answers every release download with a redirect to another host, and the
// engine's HTTP client follows none, so following them is done here. A file is
// asked for in pieces, each its own request. Only a few pieces are ever held in
// memory, a slow line has time for a file of any size, and a dropped
// connection repeats one piece rather than the whole download.
//
// The request itself is an `Asker`, so the rules are tested without a network.
//
// @tier L13 · client
// @since v0.29

#include <cstdint>
#include <filesystem>
#include <functional>
#include <installer/Releases.hpp>
#include <map>
#include <string>
#include <vector>

namespace installer {

	// Download `url` to `dest`. Returns false and fills `error` on failure.
	using Downloader =
		std::function<bool(const std::string &url, const std::filesystem::path &dest, std::string &error)>;

	// One answer to one request.
	struct WebAnswer {
		int Status = 0;

		// By lower-case name.
		std::map<std::string, std::string> Headers;

		std::vector<std::byte> Body;
	};

	// Sends one GET and waits for its answer. `range` is the value of a `Range`
	// field, or empty. Returns false and fills `error` when no answer came; an
	// answer with a bad status is still an answer. Several threads may ask at once.
	using Asker = std::function<
		bool(const std::string &url, const std::string &range, WebAnswer &answer, std::string &error)>;

	// What a download tells its owner, and how its owner ends it. Either may be
	// empty. Both are called from the threads that download: `Progress` by one at a
	// time, `Cancelled` by any.
	struct Transfer {
		// Bytes on disk, and the size of the file or zero while it is unknown.
		std::function<void(uint64_t done, uint64_t total)> Progress;

		// Whether to give up now.
		std::function<bool()> Cancelled;
	};

	// The error a cancelled job ends with.
	inline constexpr const char *CANCELLED = "Cancelled.";

	// The parts of an `http` or `https` URL.
	struct UrlParts {
		std::string Host;
		uint16_t Port = 0;
		bool Secure = false;
		std::string Target;
	};

	// Returns false for any other scheme and for a URL with no host.
	bool ParseUrl(const std::string &url, UrlParts &parts);

	// Where a redirect from `url` leads, or empty when it must not be followed: a
	// scheme other than `http` and `https`, or `https` handing over to `http`.
	std::string RedirectTarget(const std::string &url, const std::string &location);

	// An `Asker` over `engine::net::fetch` that trusts the operating system's
	// certificates, which copies share.
	Asker MakeNetworkAsker(std::function<bool()> cancelled = {});

	// Fetches a small answer, such as release JSON, a manifest or a digest.
	TextFetcher MakeTextFetcher(Asker ask);

	// Fetches files of any size, in pieces and several at once.
	//
	// @param retryWait The first pause after a failed piece, in milliseconds. It
	//                  doubles with every failure in a row.
	Downloader MakeFileFetcher(Asker ask, Transfer transfer = {}, unsigned retryWait = 500);
}

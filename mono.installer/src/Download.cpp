#include <engine/net/fetch/Client.hpp>
#include <engine/net/tls/Trust.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <fstream>
#include <installer/Download.hpp>
#include <memory>
#include <mutex>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace installer {
	namespace {

		// How much of a file one request asks for.
		constexpr uint64_t PIECE_BYTES = 8ull * 1024 * 1024;

		// What a server that ignores `Range` may send at once.
		constexpr size_t LARGEST_ANSWER = 512ull * 1024 * 1024;

		// One piece at 28 KB/s takes this long.
		constexpr std::chrono::minutes PIECE_TIMEOUT{5};

		constexpr int MAXIMUM_REDIRECTS = 5;

		// A server sends slowly at the start of every connection, so pieces one after
		// another take five times as long as the whole file at once would.
		constexpr int CONNECTIONS = 6;

		// Failures of one piece before a download gives up.
		constexpr int MAXIMUM_FAILURES = 6;

		bool IsCancelled(const std::function<bool()> &cancelled) {
			return cancelled && cancelled();
		}

		const std::string *HeaderOf(const WebAnswer &answer, const std::string &name) {
			const auto found = answer.Headers.find(name);
			return found == answer.Headers.end() ? nullptr : &found->second;
		}

		bool IsRedirect(int status) {
			return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
		}

		// Asks `url` and follows where it leads. `url` becomes the address that
		// answered, so that a later piece can go straight there.
		bool Follow(
			const Asker &ask,
			std::string &url,
			const std::string &range,
			WebAnswer &answer,
			std::string &error
		) {
			for (int hop = 0; hop <= MAXIMUM_REDIRECTS; ++hop) {
				answer = WebAnswer{};
				if (!ask(url, range, answer, error)) return false;
				if (!IsRedirect(answer.Status)) return true;
				const std::string *location = HeaderOf(answer, "location");
				const std::string next = location == nullptr ? std::string() : RedirectTarget(url, *location);
				if (next.empty()) {
					error = url + " redirects to an address that cannot be followed";
					return false;
				}
				url = next;
			}
			error = url + " redirects too many times";
			return false;
		}

		// Why a status is not a success, in words for a person.
		std::string Explain(const std::string &url, const WebAnswer &answer) {
			const std::string *remaining = HeaderOf(answer, "x-ratelimit-remaining");
			if ((answer.Status == 403 || answer.Status == 429) && remaining != nullptr && *remaining == "0") {
				return "GitHub has answered this address as often as it does in one hour. Try again later.";
			}
			return url + " answered HTTP " + std::to_string(answer.Status);
		}

		// Reads `bytes <first>-<last>/<size>`.
		bool ParseContentRange(std::string_view text, uint64_t &first, uint64_t &size) {
			if (!text.starts_with("bytes ")) return false;
			text.remove_prefix(6);
			const size_t slash = text.find('/');
			if (slash == std::string_view::npos) return false;
			const auto begin = std::from_chars(text.data(), text.data() + slash, first);
			const auto end = std::from_chars(text.data() + slash + 1, text.data() + text.size(), size);
			return begin.ec == std::errc{} && end.ec == std::errc{} && end.ptr == text.data() + text.size();
		}

		// The system's certificates, read once for every request of an `Asker`.
		struct Certificates {
			std::mutex Guard;
			std::shared_ptr<const engine::net::tls::Trust> Trust;
		};

		std::shared_ptr<const engine::net::tls::Trust> Load(Certificates &certificates, std::string &error) {
			const std::lock_guard lock(certificates.Guard);
			if (!certificates.Trust) certificates.Trust = engine::net::tls::Trust::Make({}, &error);
			if (!certificates.Trust) error = "cannot load the system's certificates: " + error;
			return certificates.Trust;
		}

		bool Fetch(
			Certificates &certificates,
			const std::function<bool()> &cancelled,
			const std::string &url,
			const std::string &range,
			WebAnswer &answer,
			std::string &error
		) {
			UrlParts parts;
			if (!ParseUrl(url, parts)) {
				error = "unsupported URL: " + url;
				return false;
			}
			engine::net::fetch::ClientSettings settings;
			settings.Answers.BodyBytes = LARGEST_ANSWER;
			settings.MaximumHeldBytes = LARGEST_ANSWER;
			settings.Timeout = PIECE_TIMEOUT;
			settings.Trust = Load(certificates, error);
			if (!settings.Trust) return false;
			const auto client = engine::net::fetch::MakeClient(settings);
			engine::net::fetch::Request request;
			request.Host = parts.Host;
			request.Port = parts.Port;
			request.Secure = parts.Secure;
			request.Target = parts.Target;
			request.Headers.push_back({"User-Agent", "atomic-installer"});
			request.Headers.push_back({"Accept", "*/*"});
			if (!range.empty()) request.Headers.push_back({"Range", range});
			std::string why;
			const engine::net::fetch::RequestId id = client->Start(std::move(request), &why);
			if (id == 0) {
				error = "cannot ask " + parts.Host + ": " + why;
				return false;
			}
			engine::net::fetch::Outcome outcome;
			while (!client->Take(outcome)) {
				if (IsCancelled(cancelled)) {
					error = CANCELLED;
					return false;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			if (!outcome.Error.empty()) {
				error = parts.Host + ": " + outcome.Error;
				return false;
			}
			answer.Status = outcome.Got.Status;
			for (const engine::net::http::Header &header : outcome.Got.Headers) {
				answer.Headers.emplace(header.Name, header.Value);
			}
			answer.Body = std::move(outcome.Got.Body);
			return true;
		}

		// Sleeps for `milliseconds`, or until cancelled.
		void Pause(unsigned milliseconds, const std::function<bool()> &cancelled) {
			const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
			while (std::chrono::steady_clock::now() < until) {
				if (IsCancelled(cancelled)) return;
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
		}

		// One file on its way to disk. Several threads fetch its pieces.
		class FileDownload {
		  public:
			FileDownload(
				const Asker &ask, const Transfer &transfer, unsigned retryWait, const std::string &url
			)
				: Ask(ask), Owner(transfer), RetryWait(retryWait), Url(url), Source(url) {}

			bool Run(const std::filesystem::path &dest, std::string &error) {
				std::error_code ignored;
				std::filesystem::create_directories(dest.parent_path(), ignored);
				Out.open(dest, std::ios::binary | std::ios::trunc);
				if (!Out) {
					error = "cannot write " + dest.string();
					return false;
				}
				// Alone, because its answer says how large the file is and where it
				// really lives.
				if (FetchPiece(0) && Total > PIECE_BYTES && Done < Total) {
					std::vector<std::thread> helpers;
					const uint64_t pieces = (Total + PIECE_BYTES - 1) / PIECE_BYTES;
					for (int index = 0; index < CONNECTIONS; ++index) {
						helpers.emplace_back([this, pieces] {
							for (uint64_t piece = Next++; piece < pieces && FetchPiece(piece);
								 piece = Next++) {}
						});
					}
					for (std::thread &helper : helpers)
						helper.join();
				}
				Out.close();
				if (Error.empty() && !Out) Error = "cannot write " + dest.string() + ". Is the disk full?";
				error = Error;
				return Error.empty();
			}

		  private:
			// How one request for a piece ended.
			enum class Attempt { Landed, Repeat, Hopeless };

			bool IsOver() {
				if (IsCancelled(Owner.Cancelled)) Fail(CANCELLED);
				const std::lock_guard lock(Guard);
				return !Error.empty();
			}

			// The first reason is the one that is told.
			void Fail(const std::string &why) {
				const std::lock_guard lock(Guard);
				if (Error.empty()) Error = why;
			}

			// Gets one piece onto the disk, however often that takes.
			bool FetchPiece(uint64_t piece) {
				for (int failures = 0; !IsOver();) {
					std::string why;
					const Attempt attempt = TryPiece(piece, why);
					if (attempt == Attempt::Landed) return true;
					if (attempt == Attempt::Hopeless || ++failures >= MAXIMUM_FAILURES) {
						if (!IsOver()) Fail("download failed: " + why);
						return false;
					}
					Pause(RetryWait << (failures - 1), Owner.Cancelled);
				}
				return false;
			}

			Attempt TryPiece(uint64_t piece, std::string &why) {
				const uint64_t first = piece * PIECE_BYTES;
				const std::string range =
					"bytes=" + std::to_string(first) + "-" + std::to_string(first + PIECE_BYTES - 1);
				std::string from;
				{
					const std::lock_guard lock(Guard);
					from = Source;
				}
				WebAnswer answer;
				if (!Follow(Ask, from, range, answer, why)) {
					Restart();
					return Attempt::Repeat;
				}
				uint64_t start = 0;
				uint64_t size = answer.Body.size();
				if (answer.Status == 206) {
					const std::string *described = HeaderOf(answer, "content-range");
					if (described == nullptr || !ParseContentRange(*described, start, size))
						start = first + 1;
				} else if (answer.Status != 200) {
					why = Explain(Url, answer);
					Restart();
					// Only the published address can say that there is no such file. One
					// it led to may merely have expired.
					const bool isRefusal = answer.Status >= 400 && answer.Status < 500;
					return isRefusal && from == Url ? Attempt::Hopeless : Attempt::Repeat;
				}
				const std::lock_guard lock(Guard);
				// A 200 is the whole file, from a server that reads no `Range`.
				const bool isWhole = answer.Status == 200 && piece == 0;
				const bool isPiece = start == first && first < size && (Total == 0 || Total == size) &&
									 answer.Body.size() == std::min(PIECE_BYTES, size - first);
				if (!isWhole && !isPiece) {
					why = Url + " answered with the wrong part of the file";
					Source = Url;
					return Attempt::Repeat;
				}
				Source = from;
				Total = size;
				Out.seekp(static_cast<std::streamoff>(first));
				Out.write(
					reinterpret_cast<const char *>(answer.Body.data()),
					static_cast<std::streamsize>(answer.Body.size())
				);
				if (!Out) {
					why = "the file cannot be written. Is the disk full?";
					return Attempt::Hopeless;
				}
				Done += answer.Body.size();
				if (Owner.Progress) Owner.Progress(Done, Total);
				return Attempt::Landed;
			}

			// Asks the published address again at the next try.
			void Restart() {
				const std::lock_guard lock(Guard);
				Source = Url;
			}

			const Asker &Ask;
			const Transfer &Owner;
			const unsigned RetryWait;
			const std::string Url;

			// The piece the next free thread takes. The first is fetched alone.
			std::atomic<uint64_t> Next{1};

			// Guards what follows.
			std::mutex Guard;
			std::string Source;
			std::ofstream Out;
			uint64_t Done = 0;
			uint64_t Total = 0;
			std::string Error;
		};

	} // namespace

	bool ParseUrl(const std::string &url, UrlParts &parts) {
		parts = UrlParts{};
		size_t start = 0;
		if (url.starts_with("https://")) {
			parts.Secure = true;
			parts.Port = 443;
			start = 8;
		} else if (url.starts_with("http://")) {
			parts.Port = 80;
			start = 7;
		} else {
			return false;
		}
		const size_t end = std::min(url.find_first_of("/?#", start), url.size());
		const std::string authority = url.substr(start, end - start);
		parts.Target = url.substr(end, url.find('#', end) - end);
		if (!parts.Target.starts_with("/")) parts.Target.insert(0, "/");
		const size_t colon = authority.rfind(':');
		parts.Host = authority.substr(0, colon);
		if (colon != std::string::npos) {
			const char *last = authority.data() + authority.size();
			const auto read = std::from_chars(authority.data() + colon + 1, last, parts.Port);
			if (read.ec != std::errc{} || read.ptr != last || parts.Port == 0) return false;
		}
		return !parts.Host.empty();
	}

	std::string RedirectTarget(const std::string &url, const std::string &location) {
		UrlParts from;
		if (location.empty() || !ParseUrl(url, from)) return {};
		std::string next = location;
		if (location.starts_with("//")) {
			next = (from.Secure ? "https:" : "http:") + location;
		} else if (location.starts_with("/")) {
			next = url.substr(0, url.find('/', url.find("://") + 3)) + location;
		}
		UrlParts to;
		if (!ParseUrl(next, to) || (from.Secure && !to.Secure)) return {};
		return next;
	}

	Asker MakeNetworkAsker(std::function<bool()> cancelled) {
		return [certificates = std::make_shared<Certificates>(), cancelled = std::move(cancelled)](
				   const std::string &url, const std::string &range, WebAnswer &answer, std::string &error
			   ) { return Fetch(*certificates, cancelled, url, range, answer, error); };
	}

	TextFetcher MakeTextFetcher(Asker ask) {
		return [ask = std::move(ask)](const std::string &url, std::string &body, std::string &error) {
			std::string from = url;
			WebAnswer answer;
			if (!Follow(ask, from, {}, answer, error)) return false;
			if (answer.Status != 200) {
				error = Explain(url, answer);
				return false;
			}
			body.assign(reinterpret_cast<const char *>(answer.Body.data()), answer.Body.size());
			return true;
		};
	}

	Downloader MakeFileFetcher(Asker ask, Transfer transfer, unsigned retryWait) {
		return [ask = std::move(ask), transfer = std::move(transfer), retryWait](
				   const std::string &url, const std::filesystem::path &dest, std::string &error
			   ) { return FileDownload(ask, transfer, retryWait, url).Run(dest, error); };
	}
}

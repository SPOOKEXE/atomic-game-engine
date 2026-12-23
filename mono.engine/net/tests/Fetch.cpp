// Requests to loopback servers that answer well, badly, late and never, with TLS
// and without, and WebSockets over the same TLS.

#include "../src/tls/Roots.hpp"
#include "fixtures/TlsPeer.hpp"

#include <engine/net/fetch/Client.hpp>
#include <engine/net/websocket/Client.hpp>
#include <engine/net/websocket/Server.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.net.fetch")
TEST_DEPENDS("engine.net.fetch.answer")
TEST_DEPENDS("engine.net.websocket")

namespace {
	using namespace engine::net;
	using namespace engine::net::fetch;
	using namespace std::chrono_literals;
	using fixtures::Conversation;
	using fixtures::Peer;

	// Generous, because the machine that runs this may be busy.
	constexpr auto PATIENCE = 60s;

	std::vector<std::byte> AsBytes(std::string_view text) {
		const auto bytes = std::as_bytes(std::span(text));
		return {bytes.begin(), bytes.end()};
	}

	std::string AsText(std::span<const std::byte> bytes) {
		return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
	}

	// The next outcome, or one that says none came.
	Outcome Next(Client &client) {
		Outcome outcome;
		const auto until = std::chrono::steady_clock::now() + PATIENCE;
		while (!client.Take(outcome)) {
			if (std::chrono::steady_clock::now() > until) {
				return {.Id = 0, .Error = "no outcome came", .Got = {}};
			}
			std::this_thread::sleep_for(1ms);
		}
		return outcome;
	}

	std::string FieldOf(const Answer &answer, std::string_view name) {
		const auto found = std::ranges::find(answer.Headers, name, &http::Header::Name);
		return found == answer.Headers.end() ? "none" : found->Value;
	}

	std::string Sized(std::string_view status, std::string_view body, std::string_view extra = {}) {
		return "HTTP/1.1 " + std::string(status) + "\r\n" + std::string(extra) +
			   "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + std::string(body);
	}

	// Answers by path, and gives the whole request back at `/echo`.
	void Serve(Conversation &with) {
		const std::string request = with.ReadRequest();
		const std::string path = request.substr(0, request.find(" HTTP/1.1"));
		if (path.ends_with(" /missing")) {
			with.Write(Sized("404 Not Found", "nothing here"));
		} else if (path.ends_with(" /moved")) {
			with.Write(Sized("302 Found", "", "Location: http://127.0.0.1:1/\r\n"));
		} else if (path.ends_with(" /chunks")) {
			with.Write("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
			for (int count = 0; count < 1000; count++) {
				with.Write("8\r\nchunk" + std::to_string(100 + count % 900) + "\r\n");
			}
			with.Write("0\r\n\r\n");
		} else if (path.ends_with(" /unsized")) {
			with.Write("HTTP/1.1 200 OK\r\n\r\nto the end");
			with.SayGoodbye();
		} else if (path.ends_with(" /unsized-cut") || path.ends_with(" /cut")) {
			with.Write(
				path.ends_with(" /cut") ? "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nhalf"
										: "HTTP/1.1 200 OK\r\n\r\nto the"
			);
		} else if (path.ends_with(" /silent")) {
			with.Read();
		} else if (path.ends_with(" /early")) {
			// Answered on the head alone, with most of the body unread.
			with.Write(Sized("413 Too Large", "no"));
		} else if (path.starts_with("HEAD ")) {
			with.Write("HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\n");
		} else {
			with.Write(Sized("200 OK", request, "X-Served: yes\r\n"));
		}
	}

	Request Ask(uint16_t port, std::string target, bool isSecure) {
		Request request;
		request.Host = "localhost";
		request.Port = port;
		request.Target = std::move(target);
		request.Secure = isSecure;
		return request;
	}

	std::shared_ptr<const tls::Trust> TrustOnly(const fixtures::Authority &authority) {
		std::string error;
		const std::vector<std::filesystem::path> files{authority.File};
		auto trust = tls::Trust::Make(files, &error);
		INFO(error);
		REQUIRE(trust != nullptr);
		return trust;
	}
}

TEST_CASE("requests carry every method and body over http and https", "[net][fetch]") {
	const fixtures::Authority authority("fetch");
	ClientSettings settings;
	settings.Trust = TrustOnly(authority);

	// Plain, TLS 1.3, and TLS 1.2.
	for (const int mode : {0, 1, 2}) {
		INFO("mode " << mode);
		const bool isSecure = mode != 0;
		Peer peer(
			Serve,
			isSecure ? std::optional(authority.Sign({.Address = std::array<uint8_t, 4>{127, 0, 0, 1}}))
					 : std::nullopt,
			mode == 2
		);
		const std::unique_ptr<Client> client = MakeClient(settings);

		const auto answer = [&](Request request) {
			std::string error;
			const RequestId id = client->Start(std::move(request), &error);
			INFO(error);
			REQUIRE(id != 0);
			Outcome outcome = Next(*client);
			CHECK(outcome.Id == id);
			return outcome;
		};

		Request request = Ask(peer.Port, "/echo?a=b", isSecure);
		request.Method = "POST";
		request.Headers = {{"X-Api-Key", "secret"}, {"Content-Type", "application/octet-stream"}};
		// Larger than one TLS record and one socket buffer, and not text.
		std::string body(300'000, '\0');
		for (size_t at = 0; at < body.size(); at++) {
			body[at] = static_cast<char>(at * 31 % 256);
		}
		request.Body = AsBytes(body);
		Outcome outcome = answer(request);
		CHECK(outcome.Error.empty());
		CHECK((outcome.Got.Status == 200 && outcome.Got.Reason == "OK"));
		CHECK(FieldOf(outcome.Got, "x-served") == "yes");
		const std::string echoed = AsText(outcome.Got.Body);
		const std::string head =
			"POST /echo?a=b HTTP/1.1\r\nHost: localhost:" + std::to_string(peer.Port) +
			"\r\nConnection: close\r\nAccept-Encoding: identity\r\nAccept: */*\r\n"
			"User-Agent: atomic-game-engine\r\nContent-Length: 300000\r\nX-Api-Key: secret\r\n"
			"Content-Type: application/octet-stream\r\n\r\n";
		CHECK(echoed.substr(0, head.size()) == head);
		CHECK(echoed.substr(head.size()) == body);

		for (const char *method : {"GET", "PUT", "PATCH", "DELETE", "OPTIONS"}) {
			Request plain = Ask(peer.Port, "/", isSecure);
			plain.Method = method;
			plain.Headers = {{"user-agent", "mine"}, {"ACCEPT", "text/plain"}};
			const std::string said = AsText(answer(plain).Got.Body);
			CHECK(said.starts_with(std::string(method) + " / HTTP/1.1\r\n"));
			// What the script gave replaces the usual value.
			CHECK((said.find("atomic-game-engine") == std::string::npos && said.find("*/*") == said.npos));
			CHECK((said.find("Content-Length: 0") != said.npos) == (method[0] == 'P'));
		}

		Request headOnly = Ask(peer.Port, "/", isSecure);
		headOnly.Method = "HEAD";
		outcome = answer(headOnly);
		CHECK((outcome.Got.Status == 200 && outcome.Got.Body.empty()));
		CHECK(FieldOf(outcome.Got, "content-length") == "1000");

		outcome = answer(Ask(peer.Port, "/missing", isSecure));
		CHECK((outcome.Error.empty() && outcome.Got.Status == 404));
		CHECK(AsText(outcome.Got.Body) == "nothing here");

		// The redirect is the answer, and nobody went where it leads.
		outcome = answer(Ask(peer.Port, "/moved", isSecure));
		CHECK((outcome.Got.Status == 302 && FieldOf(outcome.Got, "location") == "http://127.0.0.1:1/"));

		CHECK(answer(Ask(peer.Port, "/chunks", isSecure)).Got.Body.size() == 8000);

		// An end of the stream proves itself under TLS and nowhere else.
		outcome = answer(Ask(peer.Port, "/unsized", isSecure));
		if (isSecure) {
			CHECK(AsText(outcome.Got.Body) == "to the end");
		} else {
			CHECK(outcome.Error.find("may have been cut short") != std::string::npos);
		}
		outcome = answer(Ask(peer.Port, "/unsized-cut", isSecure));
		CHECK(outcome.Error.find("may have been cut short") != std::string::npos);
		outcome = answer(Ask(peer.Port, "/cut", isSecure));
		CHECK(outcome.Error.find("in the middle of its answer") != std::string::npos);
		CHECK(outcome.Got.Body.empty());

		// A literal address, which TLS has no field to ask for.
		Request literal = Ask(peer.Port, "/", isSecure);
		literal.Host = "127.0.0.1";
		CHECK(answer(literal).Got.Status == 200);

		Request early = Ask(peer.Port, "/early", isSecure);
		early.Method = "PUT";
		early.Body.resize(10);
		CHECK(answer(early).Got.Status == 413);
		CHECK(client->Requests() == 0);
	}
}

TEST_CASE("requests that are malformed or too many never reach a socket", "[net][fetch]") {
	Peer peer(Serve);
	ClientSettings settings;
	settings.MaximumRequestBodyBytes = 100;
	settings.MaximumRequestHeaderBytes = 200;
	settings.MaximumHeldBytes = 150;
	settings.MaximumInFlight = 2;
	settings.MaximumQueued = 2;
	const std::unique_ptr<Client> client = MakeClient(settings);

	const auto refusal = [&](const std::function<void(Request &)> &change) {
		Request request = Ask(peer.Port, "/", false);
		request.Method = "POST";
		change(request);
		std::string error;
		CHECK(client->Start(request, &error) == 0);
		return error;
	};
	CHECK(refusal([](Request &r) { r.Method = "CONNECT"; }).find("method") != std::string::npos);
	CHECK(refusal([](Request &r) { r.Method = "get"; }).find("method") != std::string::npos);
	CHECK(refusal([](Request &r) { r.Host = "a b"; }).find("host") != std::string::npos);
	CHECK(refusal([](Request &r) { r.Host = "a\r\nX: y"; }).find("host") != std::string::npos);
	CHECK(refusal([](Request &r) { r.Port = 0; }).find("port") != std::string::npos);
	CHECK(refusal([](Request &r) { r.Target = "/a b"; }).find("path") != std::string::npos);
	CHECK(refusal([](Request &r) { r.Target = "/\r\nX: y"; }).find("path") != std::string::npos);
	CHECK(refusal([](Request &r) { r.Secure = true; }).find("authorities") != std::string::npos);
	CHECK(refusal([](Request &r) { r.Body.resize(101); }).find("larger than 100") != std::string::npos);
	CHECK(refusal([](Request &r) {
			  r.Method = "GET";
			  r.Body.resize(1);
		  }).find("takes no body") != std::string::npos);
	CHECK(refusal([](Request &r) {
			  r.Headers = {{"A", std::string(200, 'x')}};
		  }).find("larger than 200") != std::string::npos);
	CHECK(refusal([](Request &r) { r.Headers = {{"A b", "c"}}; }).find("header name") != std::string::npos);
	CHECK(refusal([](Request &r) {
			  r.Headers = {{"A", "b\r\nC: d"}};
		  }).find("line break") != std::string::npos);
	CHECK(refusal([](Request &r) {
			  r.Headers = {{"A", "b"}, {"a", "c"}};
		  }).find("twice") != std::string::npos);
	for (const char *owned :
		 {"Host",
		  "content-length",
		  "Transfer-Encoding",
		  "Connection",
		  "Upgrade",
		  "TE",
		  "Expect",
		  "Accept-Encoding",
		  "Proxy-Authorization"}) {
		CHECK(refusal([&](Request &r) {
				  r.Headers = {{owned, "x"}};
			  }).find("set by the connection") != std::string::npos);
	}
	CHECK((client->Requests() == 0 && peer.Accepted == 0));

	// Two run, two wait, and the fifth is one too many.
	std::vector<RequestId> ids;
	std::string error;
	for (int count = 0; count < 4; count++) {
		ids.push_back(client->Start(Ask(peer.Port, count < 2 ? "/silent" : "/missing", false), &error));
		CHECK(ids.back() != 0);
	}
	CHECK(client->Start(Ask(peer.Port, "/", false), &error) == 0);
	CHECK(error == "too many requests are waiting");
	Outcome outcome;
	CHECK_FALSE(client->Take(outcome));
	// A cancelled one gives its place to the next and says nothing.
	client->Cancel(ids[0]);
	client->Cancel(ids[0]);
	for (const size_t expected : {2, 3}) {
		outcome = Next(*client);
		CHECK((outcome.Id == ids[expected] && outcome.Got.Status == 404));
	}
	client->Cancel(ids[1]);
	CHECK(client->Requests() == 0);

	// Bodies nobody has taken count, and make room again once taken.
	Request big = Ask(peer.Port, "/", false);
	big.Method = "PUT";
	big.Body.resize(100);
	REQUIRE(client->Start(big, &error) != 0);
	outcome = Next(*client);
	CHECK(outcome.Error == "too many bytes of other requests are waiting here");
	Request small = Ask(peer.Port, "/missing", false);
	for (int count = 0; count < 20; count++) {
		REQUIRE(client->Start(small, &error) != 0);
		CHECK(Next(*client).Got.Status == 404);
	}
}

TEST_CASE("requests end on time and with their client", "[net][fetch]") {
	Peer peer(Serve);
	// Accepts the connection and never says a word of TLS.
	Peer mute([](Conversation &with) {
		while (!with.Read().empty()) {}
	});
	const fixtures::Authority authority("fetch-late");
	ClientSettings settings;
	settings.Trust = TrustOnly(authority);
	settings.ConnectTimeout = 200ms;
	settings.Timeout = 60s;
	settings.MaximumInFlight = 1;
	std::unique_ptr<Client> client = MakeClient(settings);

	REQUIRE(client->Start(Ask(mute.Port, "/", true)) != 0);
	CHECK(Next(*client).Error == "could not connect in time");
	Request late = Ask(peer.Port, "/silent", false);
	late.Timeout = 200ms;
	const RequestId first = client->Start(late);
	// It waits behind the first, and its own clock runs meanwhile.
	late.Timeout = 1ms;
	const RequestId second = client->Start(late);
	Outcome outcome = Next(*client);
	CHECK((outcome.Id == second && outcome.Error == "the request took too long"));
	outcome = Next(*client);
	CHECK((outcome.Id == first && outcome.Error == "the request took too long"));

	Request nobody = Ask(1, "/", false);
	REQUIRE(client->Start(nobody) != 0);
	CHECK(Next(*client).Error.starts_with("could not connect"));
	nobody.Host = "name.invalid";
	REQUIRE(client->Start(nobody) != 0);
	CHECK_FALSE(Next(*client).Error.empty());

	// Destroyed with one running, one queued, one finished and one cancelled.
	REQUIRE(client->Start(Ask(peer.Port, "/", false)) != 0);
	while (peer.Accepted < 2) {
		std::this_thread::sleep_for(1ms);
	}
	const RequestId cancelled = client->Start(Ask(peer.Port, "/silent", false));
	client->Start(Ask(peer.Port, "/silent", false));
	client->Start(Ask(peer.Port, "/", false));
	client->Cancel(cancelled);
	const auto before = std::chrono::steady_clock::now();
	client.reset();
	CHECK(std::chrono::steady_clock::now() - before < 10s);
	// And with nothing ever asked.
	MakeClient().reset();
}

TEST_CASE("https believes only a good certificate for the host it asked", "[net][fetch][tls]") {
	const fixtures::Authority trusted("tls-trusted");
	const fixtures::Authority other("tls-other");
	ClientSettings settings;
	settings.Trust = TrustOnly(trusted);
	const std::unique_ptr<Client> client = MakeClient(settings);

	struct Case {
		const char *What;
		fixtures::Certificate Shown;
		// Part of the error, or null when the answer must arrive.
		const char *Error;
		const char *Host = "localhost";
	};
	std::vector<Case> cases;
	cases.push_back({"good", trusted.Sign({}), nullptr});
	cases.push_back({"good, in capitals", trusted.Sign({.Name = "LOCALHOST"}), nullptr});
	cases.push_back({"another host", trusted.Sign({.Name = "other.example"}), "for another host"});
	cases.push_back({"a wildcard", trusted.Sign({.Name = "*.localhost"}), "for another host"});
	// The name is right and the address is not in it.
	cases.push_back({"no address", trusted.Sign({}), "for another host", "127.0.0.1"});
	cases.push_back(
		{"another address",
		 trusted.Sign({.Address = std::array<uint8_t, 4>{127, 0, 0, 2}}),
		 "for another host",
		 "127.0.0.1"}
	);
	cases.push_back({"expired", trusted.Sign({.NotAfter = "20210101000000"}), "has expired"});
	cases.push_back({"not yet", trusted.Sign({.NotBefore = "20980101000000"}), "not valid yet"});
	cases.push_back({"another authority", other.Sign({}), "authority this machine trusts"});
	cases.push_back({"self-signed", fixtures::Issue({}), "authority this machine trusts"});
	// A server's certificate may not sign another one.
	const fixtures::Certificate leaf = trusted.Sign({.Name = "Test Authority"});
	cases.push_back({"signed by a leaf", fixtures::Issue({}, &leaf), "authority this machine trusts"});

	for (const Case &one : cases) {
		INFO(one.What);
		for (const bool isOld : {false, true}) {
			std::atomic<int> served{0};
			std::string askedFor;
			Peer peer(
				[&](Conversation &with) {
					askedFor = with.AskedFor;
					if (!with.ReadRequest().empty()) {
						served++;
						with.Write(Sized("200 OK", "ok"));
					}
				},
				one.Shown,
				isOld
			);
			Request request = Ask(peer.Port, "/", true);
			request.Host = one.Host;
			REQUIRE(client->Start(request) != 0);
			const Outcome outcome = Next(*client);
			INFO(outcome.Error);
			if (one.Error == nullptr) {
				CHECK((outcome.Got.Status == 200 && askedFor == "localhost"));
			} else {
				CHECK(outcome.Error.starts_with("no secure connection: "));
				CHECK(outcome.Error.find(one.Error) != std::string::npos);
				// The request, and any key in it, was never sent.
				CHECK(served == 0);
			}
		}
	}

	// Peers that are not TLS servers.
	Peer plain([](Conversation &with) { with.Write("HTTP/1.1 400 Bad Request\r\n\r\n"); });
	REQUIRE(client->Start(Ask(plain.Port, "/", true)) != 0);
	CHECK(Next(*client).Error.find("does not speak TLS") != std::string::npos);
	Peer leaving([](Conversation &with) { with.Read(); });
	REQUIRE(client->Start(Ask(leaving.Port, "/", true)) != 0);
	CHECK(Next(*client).Error.find("hung up during the TLS handshake") != std::string::npos);

	// A record changed on the way.
	Peer changed(
		[](Conversation &with) {
			with.ReadRequest();
			with.Write("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhalf");
			std::error_code ignored;
			const std::string forged = std::string("\x17\x03\x03\x00\x20", 5) + std::string(32, 'x');
			asio::write(with.Raw, asio::buffer(forged), ignored);
			with.Read();
		},
		trusted.Sign({})
	);
	REQUIRE(client->Start(Ask(changed.Port, "/", true)) != 0);
	CHECK(Next(*client).Error.starts_with("the connection was lost"));
}

TEST_CASE("trust reads files strictly and roots loosely", "[net][tls]") {
	const fixtures::Authority good("trust-good");
	const std::filesystem::path folder = good.File.string() + ".d";
	std::filesystem::create_directory(folder);
	const auto write = [&](const char *name, std::string_view text) {
		std::ofstream(folder / name, std::ios::binary) << text;
		return folder / name;
	};
	const auto refusal = [](const std::filesystem::path &file) {
		std::string error;
		const std::vector<std::filesystem::path> files{file};
		CHECK(tls::Trust::Make(files, &error) == nullptr);
		return error;
	};
	const std::string broken = "-----BEGIN CERTIFICATE-----\nAAAA\n-----END CERTIFICATE-----\n";
	CHECK(refusal(folder / "none").find("is not a file") != std::string::npos);
	CHECK(refusal(folder).find("is not a file") != std::string::npos);
	CHECK(refusal(write("empty", "")).find("no certificate") != std::string::npos);
	CHECK(refusal(write("text", "hello")).find("no certificate") != std::string::npos);
	CHECK(refusal(write("mixed", good.Root.Pem() + broken)).find("cannot be read") != std::string::npos);

	// DER, and two in one file.
	const std::string der(reinterpret_cast<const char *>(good.Root.Der.data()), good.Root.Der.size());
	const std::vector<std::filesystem::path> fine{
		write("der", der), write("two", good.Root.Pem() + "# a comment\n" + good.Root.Pem())
	};
	CHECK(tls::Trust::Make(fine) != nullptr);

	// The machine's own: one bad root is skipped, a file of none is passed over,
	// and with nothing at all the reason says so.
	const auto count = [](std::vector<std::filesystem::path> bundles,
						  std::vector<std::filesystem::path> directories,
						  std::string &error) {
		mbedtls_x509_crt chain;
		mbedtls_x509_crt_init(&chain);
		error = tls::AddRootsFrom(chain, bundles, directories);
		size_t found = 0;
		for (const mbedtls_x509_crt *one = &chain; one != nullptr && one->raw.p != nullptr; one = one->next) {
			found++;
		}
		mbedtls_x509_crt_free(&chain);
		return found;
	};
	std::string error;
	CHECK(
		(count({folder / "none", folder / "text", folder / "mixed"}, {folder}, error) == 1 && error.empty())
	);
	CHECK((count({folder / "none"}, {folder / "none", folder}, error) == 4 && error.empty()));
	CHECK((count({}, {folder / "none"}, error) == 0 && error.find("no root certificates") != error.npos));
	std::filesystem::remove_all(folder);
}

TEST_CASE("websockets run over TLS to a proxy in front of a plain server", "[net][websocket][tls]") {
	const fixtures::Authority authority("wss");
	std::mutex guard;
	std::condition_variable changed;
	std::vector<std::string> heard;
	const auto say = [&](std::string line) {
		const std::lock_guard lock(guard);
		heard.push_back(std::move(line));
		changed.notify_all();
	};

	websocket::Server *echo = nullptr;
	const std::unique_ptr<websocket::Server> server = websocket::Listen(
		Endpoint::LoopbackIPv4(0),
		{.Open = {},
		 .Message = [&](
						auto id, auto payload, bool binary
					) { return echo->Send(id, payload, binary) == websocket::SendResult::Sent; },
		 .Close = {}}
	);
	REQUIRE(server != nullptr);
	echo = server.get();

	// What a person puts in front of a server that has no TLS of its own.
	const auto proxy = [&](Conversation &with) {
		asio::io_context context;
		asio::ip::tcp::socket behind(context);
		behind.connect({asio::ip::address_v4::loopback(), server->Local().Port});
		// One way at a time is enough for an echo, and keeps one thread on the
		// TLS side.
		std::array<char, 65536> buffer{};
		while (true) {
			const std::string from = with.Read();
			std::error_code failure;
			if (from.empty()) {
				behind.shutdown(asio::ip::tcp::socket::shutdown_send, failure);
			} else {
				asio::write(behind, asio::buffer(from), failure);
			}
			std::this_thread::sleep_for(20ms);
			behind.non_blocking(true, failure);
			while (true) {
				const size_t bytes = behind.read_some(asio::buffer(buffer), failure);
				if (failure) {
					break;
				}
				with.Write({buffer.data(), bytes});
			}
			behind.non_blocking(false, failure);
			if (from.empty()) {
				return;
			}
		}
	};
	Peer secure(proxy, authority.Sign({}));
	Peer stranger(proxy, fixtures::Issue({}));

	websocket::ClientSettings settings;
	settings.Trust = TrustOnly(authority);
	const std::unique_ptr<websocket::Client> client = websocket::MakeClient(
		{.Open =
			 [&](auto, const auto &) {
				 say("open");
				 return true;
			 },
		 .Message =
			 [&](auto, auto payload, bool binary) {
				 say((binary ? "bytes " : "words ") + std::to_string(payload.size()));
				 return true;
			 },
		 .Close = [&](
					  auto, const websocket::CloseInfo &info
				  ) { say("closed " + std::to_string(info.Code) + " " + info.Error); }},
		settings
	);
	const auto wait = [&](size_t lines) {
		std::unique_lock lock(guard);
		REQUIRE(changed.wait_for(lock, PATIENCE, [&] { return heard.size() >= lines; }));
		return heard[lines - 1];
	};

	std::string error;
	const websocket::ConnectRequest request{
		.Host = "localhost", .Port = secure.Port, .Secure = true, .Timeout = 60s
	};
	const websocket::ConnectionId id = client->Connect(request, &error);
	REQUIRE(id != 0);
	CHECK(wait(1) == "open");
	CHECK(client->Send(id, AsBytes("hello")) == websocket::SendResult::Sent);
	CHECK(wait(2) == "words 5");
	// Several TLS records in one frame.
	CHECK(client->Send(id, AsBytes(std::string(100'000, 'x')), true) == websocket::SendResult::Sent);
	CHECK(wait(3) == "bytes 100000");
	client->Close(id, 1000, "bye");
	CHECK(wait(4) == "closed 1000 ");

	// The same checks as `https`: a stranger's certificate opens nothing.
	websocket::ConnectRequest wrong = request;
	wrong.Port = stranger.Port;
	REQUIRE(client->Connect(wrong, &error) != 0);
	CHECK(wait(5).find("authority this machine trusts") != std::string::npos);

	const std::unique_ptr<websocket::Client> trustless = websocket::MakeClient({});
	CHECK(trustless->Connect(request, &error) == 0);
	CHECK(error.find("certificate authorities") != std::string::npos);

	// Destroyed with a secure connection open.
	REQUIRE(client->Connect(request, &error) != 0);
	CHECK(wait(6) == "open");
}

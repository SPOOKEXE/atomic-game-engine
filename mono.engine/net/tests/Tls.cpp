// The TLS client against somebody on the path, who changes what the server says,
// and what a connection leaves behind when it ends in the middle of a write.

#include "../src/Stream.hpp"
#include "../src/tls/Session.hpp"
#include "fixtures/TlsPeer.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <asio/io_context.hpp>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.net.tls")

namespace {
	using namespace engine::net;
	using namespace std::chrono_literals;
	using fixtures::Require;
	using tls::Progress;

	std::shared_ptr<const tls::Trust> TrustOnly(const fixtures::Authority &authority) {
		const std::vector<std::filesystem::path> files{authority.File};
		auto trust = tls::Trust::Make(files);
		REQUIRE(trust != nullptr);
		return trust;
	}

	// The server's half of a handshake with no socket.
	struct MemoryServer {
		mbedtls_ssl_context Context;
		mbedtls_ssl_config Settings;
		mbedtls_x509_crt Chain;
		std::vector<std::byte> In;
		std::vector<std::byte> Out;

		MemoryServer(const fixtures::Certificate &certificate, bool isOldVersion) {
			mbedtls_ssl_init(&Context);
			mbedtls_ssl_config_init(&Settings);
			mbedtls_x509_crt_init(&Chain);
			Require(
				mbedtls_x509_crt_parse_der(&Chain, certificate.Der.data(), certificate.Der.size()), "a chain"
			);
			Require(
				mbedtls_ssl_config_defaults(
					&Settings, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT
				),
				"the server's settings"
			);
			if (isOldVersion) {
				mbedtls_ssl_conf_max_tls_version(&Settings, MBEDTLS_SSL_VERSION_TLS1_2);
			}
			Require(
				mbedtls_ssl_conf_own_cert(&Settings, &Chain, &certificate.Owner->Pair),
				"the server's certificate"
			);
			Require(mbedtls_ssl_setup(&Context, &Settings), "the server");
			mbedtls_ssl_set_bio(
				&Context,
				this,
				[](void *self, const unsigned char *bytes, size_t count) {
					const auto view = std::as_bytes(std::span(bytes, count));
					auto &out = static_cast<MemoryServer *>(self)->Out;
					out.insert(out.end(), view.begin(), view.end());
					return static_cast<int>(count);
				},
				[](void *self, unsigned char *into, size_t count) {
					auto &in = static_cast<MemoryServer *>(self)->In;
					const size_t taken = std::min(count, in.size());
					if (taken == 0) {
						return MBEDTLS_ERR_SSL_WANT_READ;
					}
					std::memcpy(into, in.data(), taken);
					in.erase(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(taken));
					return static_cast<int>(taken);
				},
				nullptr
			);
		}

		~MemoryServer() {
			mbedtls_ssl_free(&Context);
			mbedtls_ssl_config_free(&Settings);
			mbedtls_x509_crt_free(&Chain);
		}

		MemoryServer(const MemoryServer &) = delete;
		MemoryServer &operator=(const MemoryServer &) = delete;
	};

	struct Handshake {
		Progress Client = Progress::NeedInput;
		std::string Error;
		// What the server sent, before anybody changed it.
		std::vector<std::byte> Sent;
	};

	// Runs one handshake, with one bit of the server's byte `changed` turned over.
	Handshake Shake(
		const std::shared_ptr<const tls::Trust> &trust,
		const fixtures::Certificate &certificate,
		bool isOldVersion,
		std::optional<size_t> changed
	) {
		tls::Session client(trust, "localhost");
		MemoryServer server(certificate, isOldVersion);
		Handshake run;
		bool isServerDone = false;
		// Each turn moves a flight each way, and a handshake has three at most.
		for (int turn = 0; turn < 6 && run.Client == Progress::NeedInput; turn++) {
			run.Client = client.Handshake();
			const std::vector<std::byte> said = client.TakeOutput();
			server.In.insert(server.In.end(), said.begin(), said.end());
			if (run.Client != Progress::NeedInput) {
				break;
			}
			if (!isServerDone) {
				isServerDone = mbedtls_ssl_handshake(&server.Context) == 0;
			}
			std::vector<std::byte> answer = std::exchange(server.Out, {});
			const size_t before = run.Sent.size();
			run.Sent.insert(run.Sent.end(), answer.begin(), answer.end());
			if (changed && *changed >= before && *changed < run.Sent.size()) {
				answer[*changed - before] ^= std::byte{1};
			}
			client.Feed(answer);
		}
		run.Error = client.Error();
		return run;
	}

	// Whether this byte is the version in a record's header, which RFC 8446 tells
	// a client to pass over.
	bool IsRecordVersion(const std::vector<std::byte> &sent, size_t index) {
		for (size_t at = 0; at + 5 <= sent.size();) {
			if (index == at + 1 || index == at + 2) {
				return true;
			}
			at += 5 + (std::to_integer<size_t>(sent[at + 3]) << 8) + std::to_integer<size_t>(sent[at + 4]);
		}
		return false;
	}

	// The start of a server's answer in a version a client may be talked down to.
	std::vector<std::byte> ServerHello(uint8_t minorVersion, std::string_view endOfRandom) {
		std::string random(32 - endOfRandom.size(), 'r');
		random += endOfRandom;
		// No session, ECDHE-ECDSA with AES-128-GCM, no compression, no extensions.
		const std::string body = std::string("\x03", 1) + static_cast<char>(minorVersion) + random +
								 std::string("\x00\xC0\x2B\x00\x00\x00", 6);
		const std::string message = std::string("\x02\x00\x00", 3) + static_cast<char>(body.size()) + body;
		const std::string record =
			std::string("\x16\x03\x03\x00", 4) + static_cast<char>(message.size()) + message;
		const auto bytes = std::as_bytes(std::span(record));
		return {bytes.begin(), bytes.end()};
	}
}

TEST_CASE("a TLS handshake that somebody changed opens nothing", "[net][tls]") {
	const fixtures::Authority authority("tls-changed");
	const std::shared_ptr<const tls::Trust> trust = TrustOnly(authority);
	const fixtures::Certificate certificate = authority.Sign({});

	for (const bool isOld : {false, true}) {
		const Handshake clean = Shake(trust, certificate, isOld, std::nullopt);
		INFO(clean.Error);
		REQUIRE(clean.Client == Progress::Done);
		REQUIRE(clean.Sent.size() > 500);
		size_t refused = 0;
		// Every byte of the first message, where the version is agreed, and a
		// sample of the rest.
		for (size_t index = 0; index < clean.Sent.size(); index += index < 130 ? 1 : 7) {
			const Handshake run = Shake(trust, certificate, isOld, index);
			INFO((isOld ? "TLS 1.2" : "TLS 1.3") << ", byte " << index);
			// A signature's length varies, so the last bytes may not be there.
			const bool isChanged = index < run.Sent.size() && !IsRecordVersion(run.Sent, index);
			CHECK((run.Client != Progress::Done || !isChanged));
			refused += run.Client == Progress::Failed ? 1u : 0u;
		}
		CHECK(refused > 100);
	}

	// Talked down to an older version. The middle one is a server that would
	// speak 1.3 and says so where nobody on the path can take it out.
	const auto answer = [&](const std::vector<std::byte> &hello) {
		tls::Session client(trust, "localhost");
		CHECK(client.Handshake() == Progress::NeedInput);
		client.Feed(hello);
		return client.Handshake();
	};
	CHECK(answer(ServerHello(3, "")) == Progress::NeedInput);
	CHECK(answer(ServerHello(3, "DOWNGRD\x01")) == Progress::Failed);
	// The number of 1.3 belongs in an extension and never here (CVE-2026-115490).
	CHECK(answer(ServerHello(4, "")) == Progress::Failed);
	CHECK(answer(ServerHello(2, "")) == Progress::Failed);
	CHECK(answer(ServerHello(1, "")) == Progress::Failed);
}

TEST_CASE("a secure connection dropped in the middle of a write is freed", "[net][tls]") {
	const fixtures::Authority authority("tls-dropped");
	std::atomic<bool> isOver{false};
	// Greets, and reads nothing more.
	fixtures::Peer peer(
		[&](fixtures::Conversation &) {
			while (!isOver) {
				std::this_thread::sleep_for(1ms);
			}
		},
		authority.Sign({})
	);

	// As a request does it: its handlers hold it, and it holds the connection.
	struct Owner {
		explicit Owner(asio::io_context &context) : Wire(context) {}
		Stream Wire;
		std::vector<std::byte> Body = std::vector<std::byte>(4u * 1024u * 1024u);
	};
	std::weak_ptr<Owner> left;
	{
		asio::io_context context;
		auto owner = std::make_shared<Owner>(context);
		left = owner;
		owner->Wire.Socket().connect({asio::ip::address_v4::loopback(), peer.Port});
		std::string refused = "nothing happened";
		owner->Wire.Secure(TrustOnly(authority), "localhost", [&, owner](const std::string &why) {
			refused = why;
			owner->Wire.Write(owner->Body, [owner](std::error_code, size_t) {});
			context.stop();
		});
		context.run();
		CHECK(refused == "");
		owner->Wire.Close();
	}
	isOver = true;
	CHECK(left.expired());
}

#pragma once

// A server on a loopback port for the suites that make requests, plain or with
// TLS and a certificate made here, so that nothing expires with the repository.

#include "../../src/tls/Library.hpp"

#include <engine/core/Base64.hpp>

#include <algorithm>
#include <array>
#include <asio/buffer.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/write.hpp>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <list>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <memory>
#include <mutex>
#include <optional>
#include <psa/crypto.h>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace fixtures {

	inline void Require(int result, const char *what) {
		if (result != 0) {
			throw std::runtime_error(std::string(what) + " failed: " + std::to_string(result));
		}
	}

	// A P-256 key pair.
	struct Key {
		mbedtls_pk_context Pair;

		Key() {
			Require(engine::net::tls::LibraryFailure().empty() ? 0 : -1, "the TLS library");
			psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
			psa_set_key_type(&attributes, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
			psa_set_key_bits(&attributes, 256);
			psa_set_key_usage_flags(
				&attributes, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_EXPORT
			);
			psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
			mbedtls_svc_key_id_t made = MBEDTLS_SVC_KEY_ID_INIT;
			Require(psa_generate_key(&attributes, &made), "making a key");
			mbedtls_pk_init(&Pair);
			Require(mbedtls_pk_copy_from_psa(made, &Pair), "reading a key");
			psa_destroy_key(made);
		}

		~Key() {
			mbedtls_pk_free(&Pair);
		}

		Key(const Key &) = delete;
		Key &operator=(const Key &) = delete;
	};

	// What a certificate says.
	struct Statement {
		std::string Name = "localhost";
		std::optional<std::array<uint8_t, 4>> Address = std::nullopt;
		std::string NotBefore = "20200101000000";
		std::string NotAfter = "20991231235959";
		bool IsAuthority = false;
		// Whether `Name` is an alternative name too, as every real one is.
		bool IsNamed = true;
		// Whether it may only sign for `other.example`, said in a way that a
		// reader who does not know the rule may pass over.
		bool IsLimited = false;
	};

	struct Certificate {
		std::shared_ptr<Key> Owner = std::make_shared<Key>();
		Statement Says;
		std::vector<unsigned char> Der;

		std::string Pem() const {
			return "-----BEGIN CERTIFICATE-----\n" +
				   engine::core::EncodeBase64(std::as_bytes(std::span(Der))) +
				   "\n-----END CERTIFICATE-----\n";
		}
	};

	// Makes a certificate signed by `issuer`, or by itself without one.
	inline Certificate Issue(const Statement &says, const Certificate *issuer = nullptr) {
		Certificate made;
		made.Says = says;
		mbedtls_x509write_cert writer;
		mbedtls_x509write_crt_init(&writer);
		mbedtls_x509write_crt_set_md_alg(&writer, MBEDTLS_MD_SHA256);
		const std::array<unsigned char, 1> serial{1};
		const std::string subject = "CN=" + says.Name;
		const std::string signer = "CN=" + (issuer == nullptr ? says.Name : issuer->Says.Name);
		Require(mbedtls_x509write_crt_set_serial_raw(&writer, serial.data(), serial.size()), "a serial");
		Require(mbedtls_x509write_crt_set_subject_name(&writer, subject.c_str()), "a subject");
		Require(mbedtls_x509write_crt_set_issuer_name(&writer, signer.c_str()), "an issuer");
		Require(
			mbedtls_x509write_crt_set_validity(&writer, says.NotBefore.c_str(), says.NotAfter.c_str()),
			"a validity"
		);
		mbedtls_x509write_crt_set_subject_key(&writer, &made.Owner->Pair);
		mbedtls_x509write_crt_set_issuer_key(
			&writer, issuer == nullptr ? &made.Owner->Pair : &issuer->Owner->Pair
		);
		Require(mbedtls_x509write_crt_set_basic_constraints(&writer, says.IsAuthority ? 1 : 0, -1), "a kind");

		mbedtls_x509_san_list address{};
		mbedtls_x509_san_list name{};
		if (says.Address) {
			address.node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
			address.node.san.unstructured_name.p = const_cast<unsigned char *>(says.Address->data());
			address.node.san.unstructured_name.len = says.Address->size();
			name.next = &address;
		}
		name.node.type = MBEDTLS_X509_SAN_DNS_NAME;
		name.node.san.unstructured_name.p =
			reinterpret_cast<unsigned char *>(const_cast<char *>(says.Name.data()));
		name.node.san.unstructured_name.len = says.Name.size();
		if (!says.IsAuthority) {
			if (says.IsNamed) {
				Require(mbedtls_x509write_crt_set_subject_alternative_name(&writer, &name), "a name");
			}
			mbedtls_asn1_sequence use{};
			use.buf.tag = MBEDTLS_ASN1_OID;
			use.buf.p = reinterpret_cast<unsigned char *>(const_cast<char *>(MBEDTLS_OID_SERVER_AUTH));
			use.buf.len = MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH);
			Require(mbedtls_x509write_crt_set_ext_key_usage(&writer, &use), "a use");
		}
		if (says.IsLimited) {
			// Permitted subtrees: one, the DNS name `other.example`.
			constexpr std::string_view LIMIT = "\x30\x13\xA0\x11\x30\x0F\x82\x0Dother.example";
			Require(
				mbedtls_x509write_crt_set_extension(
					&writer,
					MBEDTLS_OID_NAME_CONSTRAINTS,
					MBEDTLS_OID_SIZE(MBEDTLS_OID_NAME_CONSTRAINTS),
					0,
					reinterpret_cast<const unsigned char *>(LIMIT.data()),
					LIMIT.size()
				),
				"a limit"
			);
		}

		std::array<unsigned char, 4096> buffer{};
		const int size = mbedtls_x509write_crt_der(&writer, buffer.data(), buffer.size());
		mbedtls_x509write_crt_free(&writer);
		Require(size > 0 ? 0 : size, "a certificate");
		// It is written at the end of the buffer.
		made.Der.assign(buffer.end() - size, buffer.end());
		return made;
	}

	// A certificate authority for one suite, and its file for a `Trust`.
	struct Authority {
		Certificate Root;
		std::filesystem::path File;

		explicit Authority(std::string_view name, bool isLimited = false)
			: Root(Issue({.Name = "Test Authority", .IsAuthority = true, .IsLimited = isLimited})) {
			std::random_device random;
			File = std::filesystem::temp_directory_path() /
				   (std::string(name) + "-" + std::to_string(random()) + ".pem");
			std::ofstream(File) << Root.Pem();
		}

		~Authority() {
			std::error_code ignored;
			std::filesystem::remove(File, ignored);
		}

		Authority(const Authority &) = delete;
		Authority &operator=(const Authority &) = delete;

		Certificate Sign(const Statement &says) const {
			return Issue(says, &Root);
		}
	};

	// Whether a read of `socket` would answer at once, with bytes or with its end.
	inline bool HasNews(asio::ip::tcp::socket &socket) {
		std::array<char, 1> byte{};
		std::error_code failure;
		socket.non_blocking(true);
		socket.receive(asio::buffer(byte), asio::socket_base::message_peek, failure);
		socket.non_blocking(false);
		return failure != asio::error::would_block;
	}

	// One accepted connection, seen from the server and read by blocking.
	class Conversation {
	  public:
		explicit Conversation(asio::ip::tcp::socket socket) : Raw(std::move(socket)) {
			mbedtls_ssl_init(&Context);
			mbedtls_ssl_config_init(&Settings);
			mbedtls_x509_crt_init(&Chain);
		}

		~Conversation() {
			Cut();
			mbedtls_ssl_free(&Context);
			mbedtls_ssl_config_free(&Settings);
			mbedtls_x509_crt_free(&Chain);
		}

		Conversation(const Conversation &) = delete;
		Conversation &operator=(const Conversation &) = delete;

		// Answers a TLS handshake. Returns whether the client went through with it.
		bool Greet(const Certificate &certificate, bool isOldVersion) {
			IsSecure = true;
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
			mbedtls_ssl_conf_sni(
				&Settings,
				[](void *self, mbedtls_ssl_context *, const unsigned char *name, size_t size) {
					static_cast<Conversation *>(self)->AskedFor.assign(
						reinterpret_cast<const char *>(name), size
					);
					return 0;
				},
				this
			);
			Require(mbedtls_ssl_setup(&Context, &Settings), "the server");
			mbedtls_ssl_set_bio(&Context, this, SendBytes, ReceiveBytes, nullptr);
			return mbedtls_ssl_handshake(&Context) == 0;
		}

		// Some bytes, or none at the end.
		std::string Read() {
			std::array<char, 16384> buffer{};
			if (!IsSecure) {
				std::error_code failure;
				const size_t bytes = Raw.read_some(asio::buffer(buffer), failure);
				return {buffer.data(), failure ? 0 : bytes};
			}
			const int bytes =
				mbedtls_ssl_read(&Context, reinterpret_cast<unsigned char *>(buffer.data()), buffer.size());
			return {buffer.data(), static_cast<size_t>(std::max(bytes, 0))};
		}

		// One whole request: its head, and as much body as it says.
		std::string ReadRequest() {
			std::string request;
			while (true) {
				const size_t head = request.find("\r\n\r\n");
				if (head != std::string::npos) {
					const size_t field = request.find("Content-Length: ");
					const size_t body = field < head ? std::stoul(request.substr(field + 16)) : 0;
					if (request.size() >= head + 4 + body) {
						return request;
					}
				}
				const std::string more = Read();
				if (more.empty()) {
					return request;
				}
				request += more;
			}
		}

		void Write(std::string_view bytes) {
			if (!IsSecure) {
				std::error_code ignored;
				asio::write(Raw, asio::buffer(bytes), ignored);
				return;
			}
			while (!bytes.empty()) {
				const int sent = mbedtls_ssl_write(
					&Context, reinterpret_cast<const unsigned char *>(bytes.data()), bytes.size()
				);
				if (sent <= 0) {
					return;
				}
				bytes.remove_prefix(static_cast<size_t>(sent));
			}
		}

		// Says that everything was sent. Without it `Cut` looks like a cut.
		void SayGoodbye() {
			mbedtls_ssl_close_notify(&Context);
		}

		// Whether `Read` has something to do: bytes, or the end of them.
		bool IsReady() {
			return mbedtls_ssl_get_bytes_avail(&Context) != 0 || HasNews(Raw);
		}

		void Cut() {
			std::error_code ignored;
			Raw.shutdown(asio::ip::tcp::socket::shutdown_both, ignored);
		}

		asio::ip::tcp::socket Raw;

		// The name the client asked for, empty when it asked for none.
		std::string AskedFor;

	  private:
		static int SendBytes(void *self, const unsigned char *bytes, size_t count) {
			std::error_code failure;
			const size_t sent =
				static_cast<Conversation *>(self)->Raw.write_some(asio::buffer(bytes, count), failure);
			return failure ? MBEDTLS_ERR_SSL_CONN_EOF : static_cast<int>(sent);
		}

		static int ReceiveBytes(void *self, unsigned char *into, size_t count) {
			std::error_code failure;
			const size_t bytes =
				static_cast<Conversation *>(self)->Raw.read_some(asio::buffer(into, count), failure);
			return failure ? 0 : static_cast<int>(bytes);
		}

		mbedtls_ssl_context Context;
		mbedtls_ssl_config Settings;
		mbedtls_x509_crt Chain;
		bool IsSecure = false;
	};

	// What a person puts in front of a server that has no TLS of its own: passes
	// everything on to `port` and back until either end closes.
	inline void Relay(Conversation &with, uint16_t port) {
		asio::io_context context;
		asio::ip::tcp::socket behind(context);
		behind.connect({asio::ip::address_v4::loopback(), port});
		std::array<char, 65536> buffer{};
		while (true) {
			if (with.IsReady()) {
				const std::string from = with.Read();
				std::error_code failure;
				asio::write(behind, asio::buffer(from), failure);
				if (from.empty() || failure) {
					return;
				}
			} else if (HasNews(behind)) {
				std::error_code failure;
				const size_t bytes = behind.read_some(asio::buffer(buffer), failure);
				if (failure) {
					with.SayGoodbye();
					return;
				}
				with.Write({buffer.data(), bytes});
			} else {
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
		}
	}

	// Listens, and runs `serve` on a thread for each connection.
	class Peer {
	  public:
		using Serve = std::function<void(Conversation &)>;

		// @param certificate What to answer TLS with. Without it the peer speaks
		//                    plainly.
		explicit Peer(Serve serve, std::optional<Certificate> certificate = {}, bool isOldVersion = false)
			: Handler(std::move(serve)), Shown(std::move(certificate)), IsOldVersion(isOldVersion),
			  Acceptor(Context, {asio::ip::address_v4::loopback(), 0}) {
			Port = Acceptor.local_endpoint().port();
			Listener = std::thread([this] { Listen(); });
		}

		~Peer() {
			IsEnding = true;
			// A connection is what wakes a blocked accept everywhere.
			std::error_code ignored;
			asio::ip::tcp::socket(Context).connect({asio::ip::address_v4::loopback(), Port}, ignored);
			Listener.join();
			{
				const std::lock_guard lock(Guard);
				for (Conversation &conversation : Conversations) {
					conversation.Cut();
				}
			}
			for (std::thread &worker : Workers) {
				worker.join();
			}
		}

		Peer(const Peer &) = delete;
		Peer &operator=(const Peer &) = delete;

		uint16_t Port = 0;
		std::atomic<int> Accepted{0};

	  private:
		void Listen() {
			while (true) {
				asio::ip::tcp::socket socket(Context);
				std::error_code failure;
				Acceptor.accept(socket, failure);
				if (IsEnding) {
					return;
				}
				if (failure) {
					continue;
				}
				Accepted++;
				Conversation *made = nullptr;
				{
					const std::lock_guard lock(Guard);
					made = &Conversations.emplace_back(std::move(socket));
				}
				Workers.emplace_back([this, made] {
					if (!Shown || made->Greet(*Shown, IsOldVersion)) {
						Handler(*made);
					}
					made->Cut();
				});
			}
		}

		Serve Handler;
		const std::optional<Certificate> Shown;
		const bool IsOldVersion;
		asio::io_context Context;
		asio::ip::tcp::acceptor Acceptor;
		std::atomic<bool> IsEnding{false};
		std::mutex Guard;
		std::list<Conversation> Conversations;
		std::vector<std::thread> Workers;
		std::thread Listener;
	};
}

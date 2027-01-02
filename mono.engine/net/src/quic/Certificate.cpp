#include <engine/core/SecureWipe.hpp>
#include <engine/net/quic/Certificate.hpp>
#include <engine/net/quic/Crypto.hpp>
#include <engine/net/quic/Tls.hpp>

#include <algorithm>
#include <chrono>
#include <cryptopp/dsa.h>
#include <cryptopp/eccrypto.h>
#include <cryptopp/oids.h>
#include <cryptopp/osrng.h>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>

namespace engine::net::quic {
	namespace {
		// The deterministic nonce of RFC 6979, so equal input signs to equal bytes.
		using Ecdsa = CryptoPP::ECDSA_RFC6979<CryptoPP::ECP, CryptoPP::SHA256>;

		constexpr int64_t DAY_SECONDS = 86400;
		// The first second of the year 10000, which no X.509 time can hold.
		constexpr int64_t END_OF_TIME = 253402300800;

		using Bytes = std::vector<std::byte>;

		// The few ASN.1 tags this certificate needs.
		//@{
		constexpr uint8_t DER_INTEGER = 0x02;
		constexpr uint8_t DER_BIT_STRING = 0x03;
		constexpr uint8_t DER_UTF8 = 0x0c;
		constexpr uint8_t DER_UTC_TIME = 0x17;
		constexpr uint8_t DER_GENERAL_TIME = 0x18;
		constexpr uint8_t DER_SEQUENCE = 0x30;
		constexpr uint8_t DER_SET = 0x31;
		constexpr uint8_t DER_VERSION = 0xa0;
		//@}

		// Object identifiers with their tag and length.
		//@{
		constexpr std::array<uint8_t, 10> ECDSA_WITH_SHA256{
			0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x02
		};
		constexpr std::array<uint8_t, 9> EC_PUBLIC_KEY{0x06, 0x07, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02, 0x01};
		constexpr std::array<uint8_t, 10> P256{0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07};
		constexpr std::array<uint8_t, 5> COMMON_NAME{0x06, 0x03, 0x55, 0x04, 0x03};
		//@}

		// The extensions, whole: basic constraints, critical, saying that this is no authority. X.509
		// lets a certificate have none, and Chrome refuses one that does.
		constexpr std::array<uint8_t, 18> EXTENSIONS{
			0xa3,
			0x10,
			0x30,
			0x0e,
			0x30,
			0x0c,
			0x06,
			0x03,
			0x55,
			0x1d,
			0x13,
			0x01,
			0x01,
			0xff,
			0x04,
			0x02,
			0x30,
			0x00
		};

		Bytes Element(uint8_t tag, std::initializer_list<std::span<const std::byte>> parts) {
			size_t size = 0;
			for (const auto &part : parts)
				size += part.size();
			Bytes out{static_cast<std::byte>(tag)};
			// In the fewest bytes that hold it. Browsers refuse a certificate with a longer length.
			if (size >= 0x100) {
				out.push_back(std::byte{0x82});
				out.push_back(static_cast<std::byte>(size >> 8));
			} else if (size >= 0x80) {
				out.push_back(std::byte{0x81});
			}
			out.push_back(static_cast<std::byte>(size & 0xff));
			for (const auto &part : parts)
				out.insert(out.end(), part.begin(), part.end());
			return out;
		}

		// A positive integer: no leading zeros, and one more when the top bit would read as a sign.
		Bytes Integer(std::span<const std::byte> value) {
			while (value.size() > 1 && value.front() == std::byte{0})
				value = value.subspan(1);
			const std::array<std::byte, 1> sign{};
			const bool negative = (value.front() & std::byte{0x80}) != std::byte{0};
			return Element(DER_INTEGER, {std::span(sign).first(negative ? 1 : 0), value});
		}

		Bytes Time(int64_t unixSeconds) {
			const std::chrono::sys_seconds at{std::chrono::seconds(unixSeconds)};
			const auto day = std::chrono::floor<std::chrono::days>(at);
			const std::chrono::year_month_day date(day);
			const std::chrono::hh_mm_ss clock(at - day);
			const int year = int(date.year());
			// RFC 5280: two digits for the year until 2049, and four from then on.
			const bool brief = year >= 1950 && year < 2050;
			std::string text;
			const auto digits = [&text](int64_t value, size_t count) {
				const std::string written = std::to_string(value);
				text.append(count - std::min(count, written.size()), '0');
				text += written;
			};
			digits(brief ? year % 100 : year, brief ? 2 : 4);
			digits(unsigned(date.month()), 2);
			digits(unsigned(date.day()), 2);
			digits(clock.hours().count(), 2);
			digits(clock.minutes().count(), 2);
			digits(clock.seconds().count(), 2);
			text += 'Z';
			return Element(brief ? DER_UTC_TIME : DER_GENERAL_TIME, {std::as_bytes(std::span(text))});
		}

		const CryptoPP::byte *Plain(std::span<const std::byte> bytes) {
			return reinterpret_cast<const CryptoPP::byte *>(bytes.data());
		}
	}

	std::shared_ptr<const PageCertificate>
	PageCertificate::Make(std::span<const std::byte> seed, int64_t unixSeconds) {
		if (seed.size() != IDENTITY_SEED_BYTES || unixSeconds < 0 ||
			unixSeconds >= END_OF_TIME - 2 * PERIOD_SECONDS)
			return nullptr;
		std::shared_ptr<PageCertificate> made(new PageCertificate);

		// A key of its own, so nothing signed with it says anything about the identity.
		const CryptoPP::DL_GroupParameters_EC<CryptoPP::ECP> curve(CryptoPP::ASN1::secp256r1());
		const auto wide = [&seed](std::string_view label) {
			std::array<std::byte, 48> drawn{};
			const auto secret = Hmac(std::as_bytes(std::span(label)), seed);
			for (size_t block = 0, at = 0; at < drawn.size(); block++, at += 32) {
				const std::array<std::byte, 1> index{static_cast<std::byte>(block)};
				const auto part = Hmac(secret, index);
				std::memcpy(drawn.data() + at, part.data(), std::min<size_t>(32, drawn.size() - at));
			}
			return drawn;
		};
		auto drawn = wide("atomic page certificate key");
		// Sixteen bytes more than the group order holds, so the remainder favours no key.
		const CryptoPP::Integer exponent =
			CryptoPP::Integer(Plain(drawn), drawn.size()) % (curve.GetSubgroupOrder() - 1) + 1;
		core::SecureWipe(drawn);
		exponent.Encode(reinterpret_cast<CryptoPP::byte *>(made->Secret.data()), made->Secret.size());
		const CryptoPP::ECP::Point point = curve.ExponentiateBase(exponent);
		curve.GetCurve().EncodePoint(reinterpret_cast<CryptoPP::byte *>(made->Point.data()), point, false);

		const int64_t period = unixSeconds / PERIOD_SECONDS;
		const int64_t from = period * PERIOD_SECONDS;
		made->Until = from + PERIOD_SECONDS;

		const std::array<std::byte, 1> versionThree{std::byte{2}};
		std::array<std::byte, 8> serial{};
		for (size_t index = 0; index < serial.size(); index++)
			serial[index] = static_cast<std::byte>(uint64_t(period + 1) >> (56 - 8 * index));
		const auto algorithm = Element(DER_SEQUENCE, {std::as_bytes(std::span(ECDSA_WITH_SHA256))});
		constexpr std::string_view NAME = "atomic";
		const auto name = Element(
			DER_SEQUENCE,
			{Element(
				DER_SET,
				{Element(
					DER_SEQUENCE,
					{std::as_bytes(std::span(COMMON_NAME)),
					 Element(DER_UTF8, {std::as_bytes(std::span(NAME))})}
				)}
			)}
		);
		const std::array<std::byte, 1> wholeBytes{};
		const auto content = Element(
			DER_SEQUENCE,
			{Element(DER_VERSION, {Integer(versionThree)}),
			 Integer(serial),
			 algorithm,
			 name,
			 Element(
				 DER_SEQUENCE, {Time(std::max<int64_t>(from - DAY_SECONDS, 0)), Time(from + 12 * DAY_SECONDS)}
			 ),
			 name,
			 Element(
				 DER_SEQUENCE,
				 {Element(
					  DER_SEQUENCE, {std::as_bytes(std::span(EC_PUBLIC_KEY)), std::as_bytes(std::span(P256))}
				  ),
				  Element(DER_BIT_STRING, {wholeBytes, made->Point})}
			 ),
			 std::as_bytes(std::span(EXTENSIONS))}
		);
		made->Encoded = Element(
			DER_SEQUENCE, {content, algorithm, Element(DER_BIT_STRING, {wholeBytes, made->Sign(content)})}
		);
		made->Digested = Digest(made->Encoded);
		return made;
	}

	PageCertificate::~PageCertificate() {
		core::SecureWipe(Secret);
	}

	std::vector<std::byte> PageCertificate::Sign(std::span<const std::byte> content) const {
		Ecdsa::Signer signer;
		signer.AccessKey().Initialize(
			CryptoPP::ASN1::secp256r1(), CryptoPP::Integer(Plain(Secret), Secret.size())
		);
		std::array<std::byte, 64> pair{};
		// The nonce is not drawn from it. It blinds the arithmetic.
		CryptoPP::AutoSeededRandomPool random;
		signer.SignMessage(
			random, Plain(content), content.size(), reinterpret_cast<CryptoPP::byte *>(pair.data())
		);
		const std::span<const std::byte> both(pair);
		return Element(DER_SEQUENCE, {Integer(both.first(32)), Integer(both.last(32))});
	}

	bool PageCertificate::Verifies(
		std::span<const std::byte> content, std::span<const std::byte> signature
	) const {
		std::array<std::byte, 64> pair{};
		try {
			if (CryptoPP::DSAConvertSignatureFormat(
					reinterpret_cast<CryptoPP::byte *>(pair.data()),
					pair.size(),
					CryptoPP::DSA_P1363,
					Plain(signature),
					signature.size(),
					CryptoPP::DSA_DER
				) != pair.size())
				return false;
		} catch (const CryptoPP::Exception &) {
			// Bytes that are no DER, or numbers wider than the curve.
			return false;
		}
		CryptoPP::ECDSA<CryptoPP::ECP, CryptoPP::SHA256>::Verifier verifier;
		CryptoPP::ECP::Point point;
		const CryptoPP::DL_GroupParameters_EC<CryptoPP::ECP> curve(CryptoPP::ASN1::secp256r1());
		if (!curve.GetCurve().DecodePoint(point, Plain(Point), Point.size())) return false;
		verifier.AccessKey().Initialize(CryptoPP::ASN1::secp256r1(), point);
		return verifier.VerifyMessage(Plain(content), content.size(), Plain(pair), pair.size());
	}
}

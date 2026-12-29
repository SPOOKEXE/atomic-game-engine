#include <engine/core/Profiling.hpp>
#include <engine/core/SecureWipe.hpp>
#include <engine/net/quic/Crypto.hpp>

#include <array>
#include <cryptopp/aes.h>
#include <cryptopp/chacha.h>
#include <cryptopp/chachapoly.h>
#include <cryptopp/gcm.h>
#include <cryptopp/hmac.h>
#include <cryptopp/misc.h>
#include <cryptopp/sha.h>
#include <cstring>
#include <memory>
#include <vector>

namespace engine::net::quic {

	namespace {
		// A readable address for a span that may be empty.
		//
		// Empty associated data and an empty payload are both ordinary in QUIC -
		// an ACK-only packet has no plaintext worth naming - and a null pointer
		// with a zero length trips Crypto++'s own assertions in a debug build.
		// The same guard `Cipher.cpp` keeps, for the same reason.
		const CryptoPP::byte *Address(std::span<const std::byte> bytes) {
			static const CryptoPP::byte NOTHING = 0;
			return bytes.empty() ? &NOTHING : reinterpret_cast<const CryptoPP::byte *>(bytes.data());
		}

		CryptoPP::byte *Address(std::span<std::byte> bytes) {
			static CryptoPP::byte NOTHING = 0;
			return bytes.empty() ? &NOTHING : reinterpret_cast<CryptoPP::byte *>(bytes.data());
		}

		// The salt every QUIC version 1 Initial key is extracted under. RFC 9001
		// §5.2, and it is published rather than secret - see `InitialKeys`.
		constexpr std::array<uint8_t, 20> INITIAL_SALT{0x38, 0x76, 0x2c, 0xf7, 0xf5, 0x59, 0x34,
													   0xb3, 0x4d, 0x17, 0x9a, 0xe6, 0xa4, 0xc8,
													   0x0c, 0xad, 0xcc, 0xbb, 0x7f, 0x0a};

		std::span<const std::byte> AsBytes(std::span<const uint8_t> raw) {
			return {reinterpret_cast<const std::byte *>(raw.data()), raw.size()};
		}
	}

	size_t KeyBytes(Aead aead) {
		switch (aead) {
		case Aead::Aes128Gcm:
			return 16;
		case Aead::Aes256Gcm:
		case Aead::ChaCha20Poly1305:
			return 32;
		}
		return 0;
	}

	size_t KeyBytes(HeaderCipher cipher) {
		switch (cipher) {
		case HeaderCipher::Aes128:
			return 16;
		case HeaderCipher::Aes256:
		case HeaderCipher::ChaCha20:
			return 32;
		}
		return 0;
	}

	std::array<std::byte, SECRET_BYTES>
	Extract(std::span<const std::byte> salt, std::span<const std::byte> material) {
		// RFC 5869 §2.2: an absent salt is a string of `HashLen` zeros, and an
		// empty span is how a caller spells absent. TLS 1.3's key schedule
		// depends on this - its first extract passes exactly that.
		std::array<std::byte, SECRET_BYTES> zeros{};
		const std::span<const std::byte> key = salt.empty() ? std::span<const std::byte>(zeros) : salt;

		std::array<std::byte, SECRET_BYTES> result{};
		CryptoPP::HMAC<CryptoPP::SHA256> hmac(
			reinterpret_cast<const CryptoPP::byte *>(key.data()), key.size()
		);
		hmac.Update(Address(material), material.size());
		hmac.Final(reinterpret_cast<CryptoPP::byte *>(result.data()));
		return result;
	}

	std::array<std::byte, SECRET_BYTES> Digest(std::span<const std::byte> data) {
		std::array<std::byte, SECRET_BYTES> result{};
		CryptoPP::SHA256 sha;
		sha.CalculateDigest(reinterpret_cast<CryptoPP::byte *>(result.data()), Address(data), data.size());
		return result;
	}

	std::array<std::byte, SECRET_BYTES>
	Hmac(std::span<const std::byte> key, std::span<const std::byte> data) {
		std::array<std::byte, SECRET_BYTES> result{};
		CryptoPP::HMAC<CryptoPP::SHA256> hmac(
			reinterpret_cast<const CryptoPP::byte *>(key.data()), key.size()
		);
		hmac.Update(Address(data), data.size());
		hmac.Final(reinterpret_cast<CryptoPP::byte *>(result.data()));
		return result;
	}

	bool SameBytes(std::span<const std::byte> left, std::span<const std::byte> right) {
		if (left.size() != right.size()) {
			return false;
		}
		return CryptoPP::VerifyBufsEqual(Address(left), Address(right), left.size());
	}

	bool ExpandLabel(std::span<const std::byte> secret, std::string_view label, std::span<std::byte> out) {
		return ExpandLabel(secret, label, {}, out);
	}

	bool ExpandLabel(
		std::span<const std::byte> secret,
		std::string_view label,
		std::span<const std::byte> context,
		std::span<std::byte> out
	) {
		// RFC 8446 §7.1. One expansion produces at most 255 hashes' worth, and
		// nothing here asks for more than 32 bytes - the check is here so that a
		// future caller that does gets a refusal rather than a truncation.
		if (out.size() > 255 * SECRET_BYTES) {
			return false;
		}
		// The prefix is added here rather than by the caller. A label somebody
		// spelled `tls13 quic key` themselves derives a different key on one side
		// of a connection and not the other, and the failure is "the handshake
		// does not complete" with nothing pointing at it.
		constexpr std::string_view PREFIX = "tls13 ";
		if (PREFIX.size() + label.size() > 255 || context.size() > 255) {
			return false;
		}

		std::vector<uint8_t> info;
		info.reserve(4 + PREFIX.size() + label.size() + context.size());
		info.push_back(static_cast<uint8_t>(out.size() >> 8));
		info.push_back(static_cast<uint8_t>(out.size() & 0xff));
		info.push_back(static_cast<uint8_t>(PREFIX.size() + label.size()));
		for (const char letter : PREFIX) {
			info.push_back(static_cast<uint8_t>(letter));
		}
		for (const char letter : label) {
			info.push_back(static_cast<uint8_t>(letter));
		}
		info.push_back(static_cast<uint8_t>(context.size()));
		for (const std::byte value : context) {
			info.push_back(static_cast<uint8_t>(value));
		}

		// RFC 5869 §2.3's expansion, written out rather than taken from
		// Crypto++'s `HKDF`, because that class only offers extract and expand
		// together and QUIC needs the two halves apart.
		CryptoPP::HMAC<CryptoPP::SHA256> hmac(
			reinterpret_cast<const CryptoPP::byte *>(secret.data()), secret.size()
		);
		std::array<CryptoPP::byte, SECRET_BYTES> block{};
		size_t written = 0;
		uint8_t counter = 0;
		while (written < out.size()) {
			counter++;
			hmac.Restart();
			if (counter > 1) {
				hmac.Update(block.data(), block.size());
			}
			hmac.Update(info.data(), info.size());
			hmac.Update(&counter, 1);
			hmac.Final(block.data());

			const size_t taking = std::min(block.size(), out.size() - written);
			std::memcpy(out.data() + written, block.data(), taking);
			written += taking;
		}
		core::SecureWipe(block);
		return true;
	}

	PacketKeys DeriveKeys(std::span<const std::byte> secret, Aead aead, HeaderCipher header) {
		PacketKeys keys;
		keys.KeyLength = KeyBytes(aead);
		keys.HeaderKeyLength = KeyBytes(header);
		ExpandLabel(secret, "quic key", {keys.Key.data(), keys.KeyLength});
		ExpandLabel(secret, "quic iv", keys.Iv);
		ExpandLabel(secret, "quic hp", {keys.HeaderKey.data(), keys.HeaderKeyLength});
		return keys;
	}

	std::array<std::byte, SECRET_BYTES> NextSecret(std::span<const std::byte> secret) {
		std::array<std::byte, SECRET_BYTES> next{};
		ExpandLabel(secret, "quic ku", next);
		return next;
	}

	InitialKeys DeriveInitialKeys(std::span<const std::byte> destination) {
		const auto initial = Extract(AsBytes(std::span<const uint8_t>(INITIAL_SALT)), destination);

		std::array<std::byte, SECRET_BYTES> client{};
		std::array<std::byte, SECRET_BYTES> server{};
		ExpandLabel(initial, "client in", client);
		ExpandLabel(initial, "server in", server);

		InitialKeys keys;
		keys.Client = DeriveKeys(client, Aead::Aes128Gcm, HeaderCipher::Aes128);
		keys.Server = DeriveKeys(server, Aead::Aes128Gcm, HeaderCipher::Aes128);
		core::SecureWipe(client);
		core::SecureWipe(server);
		return keys;
	}

	std::array<std::byte, NONCE_BYTES> NonceFor(std::span<const std::byte> iv, uint64_t packetNumber) {
		std::array<std::byte, NONCE_BYTES> nonce{};
		const size_t length = std::min(iv.size(), nonce.size());
		std::memcpy(nonce.data(), iv.data(), length);

		// RFC 9001 §5.3: the packet number is left-padded to the IV's length and
		// exclusive-ORed in, so the last eight bytes are the ones that move.
		for (size_t index = 0; index < sizeof(packetNumber) && index < length; index++) {
			const auto shift = static_cast<unsigned>(8 * index);
			nonce[length - 1 - index] ^= static_cast<std::byte>((packetNumber >> shift) & 0xff);
		}
		return nonce;
	}

	// One side is built when it is first asked for: a key seals or opens and
	// never both, and the schedule of the other half would be wasted.
	struct PacketCipher::Schedule {
		Aead Suite = Aead::Aes128Gcm;
		std::array<std::byte, MAXIMUM_KEY_BYTES> Key{};
		size_t KeyLength = 0;
		std::unique_ptr<CryptoPP::AuthenticatedSymmetricCipher> Sealing;
		std::unique_ptr<CryptoPP::AuthenticatedSymmetricCipher> Opening;

		~Schedule() {
			core::SecureWipe(Key);
		}

		// Keys one side. Crypto++ takes a key only together with a nonce, so it
		// gets zeros here: every packet states its own before a byte is
		// processed, and nothing is ever sealed under this one.
		void Prepare(std::unique_ptr<CryptoPP::AuthenticatedSymmetricCipher> &side) {
			const std::array<CryptoPP::byte, NONCE_BYTES> placeholder{};
			side->SetKeyWithIV(
				reinterpret_cast<const CryptoPP::byte *>(Key.data()),
				KeyLength,
				placeholder.data(),
				placeholder.size()
			);
		}

		CryptoPP::AuthenticatedSymmetricCipher &Sealer() {
			if (Sealing == nullptr) {
				if (Suite == Aead::ChaCha20Poly1305)
					Sealing = std::make_unique<CryptoPP::ChaCha20Poly1305::Encryption>();
				else
					Sealing = std::make_unique<CryptoPP::GCM<CryptoPP::AES>::Encryption>();
				Prepare(Sealing);
			}
			return *Sealing;
		}

		CryptoPP::AuthenticatedSymmetricCipher &Opener() {
			if (Opening == nullptr) {
				if (Suite == Aead::ChaCha20Poly1305)
					Opening = std::make_unique<CryptoPP::ChaCha20Poly1305::Decryption>();
				else
					Opening = std::make_unique<CryptoPP::GCM<CryptoPP::AES>::Decryption>();
				Prepare(Opening);
			}
			return *Opening;
		}
	};

	PacketCipher::PacketCipher() = default;
	PacketCipher::~PacketCipher() = default;
	PacketCipher::PacketCipher(PacketCipher &&) noexcept = default;
	PacketCipher &PacketCipher::operator=(PacketCipher &&) noexcept = default;

	PacketCipher::PacketCipher(Aead aead, std::span<const std::byte> key) {
		// Zero is a suite `KeyBytes` does not know.
		if (key.empty() || key.size() != KeyBytes(aead)) return;
		Held = std::make_unique<Schedule>();
		Held->Suite = aead;
		Held->KeyLength = key.size();
		std::memcpy(Held->Key.data(), key.data(), key.size());
	}

	bool PacketCipher::Seal(
		std::span<const std::byte> nonce,
		std::span<const std::byte> associatedData,
		std::span<const std::byte> plaintext,
		std::span<std::byte> out
	) {
		ENGINE_PROFILE_CAT("quic::Seal", core::ProfileCategory::Network);

		if (Held == nullptr || nonce.size() != NONCE_BYTES || out.size() != plaintext.size() + TAG_BYTES) {
			return false;
		}

		auto *cipher = Address(out);
		Held->Sealer().EncryptAndAuthenticate(
			cipher,
			cipher + plaintext.size(),
			TAG_BYTES,
			reinterpret_cast<const CryptoPP::byte *>(nonce.data()),
			static_cast<int>(nonce.size()),
			Address(associatedData),
			associatedData.size(),
			Address(plaintext),
			plaintext.size()
		);
		return true;
	}

	bool PacketCipher::Open(
		std::span<const std::byte> nonce,
		std::span<const std::byte> associatedData,
		std::span<const std::byte> ciphertext,
		std::span<std::byte> out
	) {
		ENGINE_PROFILE_CAT("quic::Open", core::ProfileCategory::Network);

		if (Held == nullptr || nonce.size() != NONCE_BYTES) {
			return false;
		}
		// A frame shorter than the tag is the one refusal allowed to be cheap:
		// there is nothing to compare in constant time against, and the length it
		// leaks is the length the attacker chose. `Cipher.hpp` measures the same
		// distinction.
		if (ciphertext.size() < TAG_BYTES || out.size() != ciphertext.size() - TAG_BYTES) {
			return false;
		}

		const size_t bodyLength = ciphertext.size() - TAG_BYTES;
		const auto *body = Address(ciphertext);
		return Held->Opener().DecryptAndVerify(
			Address(out),
			body + bodyLength,
			TAG_BYTES,
			reinterpret_cast<const CryptoPP::byte *>(nonce.data()),
			static_cast<int>(nonce.size()),
			Address(associatedData),
			associatedData.size(),
			body,
			bodyLength
		);
	}

	bool Seal(
		Aead aead,
		std::span<const std::byte> key,
		std::span<const std::byte> nonce,
		std::span<const std::byte> associatedData,
		std::span<const std::byte> plaintext,
		std::span<std::byte> out
	) {
		return PacketCipher(aead, key).Seal(nonce, associatedData, plaintext, out);
	}

	bool Open(
		Aead aead,
		std::span<const std::byte> key,
		std::span<const std::byte> nonce,
		std::span<const std::byte> associatedData,
		std::span<const std::byte> ciphertext,
		std::span<std::byte> out
	) {
		return PacketCipher(aead, key).Open(nonce, associatedData, ciphertext, out);
	}

	// Only the engine `Cipher` names is keyed. Both wipe themselves.
	struct HeaderMasker::Schedule {
		HeaderCipher Cipher = HeaderCipher::Aes128;
		CryptoPP::AES::Encryption Block;

		// `ChaChaTLS` rather than `ChaCha`: the original cipher takes a 64-bit
		// nonce with a 64-bit counter, and RFC 8439's IETF variant - which is
		// what RFC 9001 §5.4.4 names - splits it 96 and 32. The two are
		// different functions of the same key, so the wrong one produces a mask
		// that is wrong in a way nothing reports.
		CryptoPP::ChaChaTLS::Encryption Stream;
	};

	HeaderMasker::HeaderMasker() = default;
	HeaderMasker::~HeaderMasker() = default;
	HeaderMasker::HeaderMasker(HeaderMasker &&) noexcept = default;
	HeaderMasker &HeaderMasker::operator=(HeaderMasker &&) noexcept = default;

	HeaderMasker::HeaderMasker(HeaderCipher cipher, std::span<const std::byte> key) {
		if (key.empty() || key.size() != KeyBytes(cipher)) return;
		Held = std::make_unique<Schedule>();
		Held->Cipher = cipher;
		const auto *bytes = reinterpret_cast<const CryptoPP::byte *>(key.data());
		if (cipher == HeaderCipher::ChaCha20) {
			// The sample replaces this nonce for every packet.
			const std::array<CryptoPP::byte, 12> placeholder{};
			Held->Stream.SetKeyWithIV(bytes, key.size(), placeholder.data(), placeholder.size());
		} else {
			Held->Block.SetKey(bytes, key.size());
		}
	}

	bool HeaderMasker::Mask(std::span<const std::byte> sample, std::span<std::byte> out) {
		if (Held == nullptr || sample.size() < SAMPLE_BYTES || out.size() != MASK_BYTES) {
			return false;
		}

		if (Held->Cipher != HeaderCipher::ChaCha20) {
			// One ECB block over the sample, RFC 9001 §5.4.3. ECB is a keystream
			// generator here rather than an encryption mode - there is one block,
			// it is never chained, and the first five bytes of it are the mask.
			std::array<CryptoPP::byte, 16> block{};
			Held->Block.ProcessBlock(reinterpret_cast<const CryptoPP::byte *>(sample.data()), block.data());
			std::memcpy(out.data(), block.data(), MASK_BYTES);
			core::SecureWipe(block);
			return true;
		}

		// RFC 9001 §5.4.4: the first four bytes of the sample are the block
		// counter, little-endian, and the remaining twelve are the nonce. The
		// mask is the keystream, so five zero bytes are encrypted.
		uint32_t counter = 0;
		for (size_t index = 0; index < 4; index++) {
			counter |= static_cast<uint32_t>(sample[index]) << (8 * index);
		}
		Held->Stream.Resynchronize(reinterpret_cast<const CryptoPP::byte *>(sample.data()) + 4, 12);
		Held->Stream.Seek(static_cast<CryptoPP::lword>(counter) * 64);

		const std::array<CryptoPP::byte, MASK_BYTES> zeros{};
		Held->Stream.ProcessData(reinterpret_cast<CryptoPP::byte *>(out.data()), zeros.data(), MASK_BYTES);
		return true;
	}

	bool Mask(
		HeaderCipher cipher,
		std::span<const std::byte> key,
		std::span<const std::byte> sample,
		std::span<std::byte> out
	) {
		return HeaderMasker(cipher, key).Mask(sample, out);
	}
}

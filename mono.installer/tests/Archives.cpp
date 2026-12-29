#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <installer/Archives.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

TEST_SUITE_ID("installer.archives")

using namespace installer;

namespace {
	namespace fs = std::filesystem;

	uint32_t Crc32(const std::string &data) {
		static const std::array<uint32_t, 256> table = [] {
			std::array<uint32_t, 256> values{};
			for (uint32_t i = 0; i < 256; ++i) {
				uint32_t crc = i;
				for (int bit = 0; bit < 8; ++bit) crc = (crc & 1) ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
				values[i] = crc;
			}
			return values;
		}();
		uint32_t crc = 0xffffffffu;
		for (unsigned char byte : data) crc = table[(crc ^ byte) & 0xff] ^ (crc >> 8);
		return crc ^ 0xffffffffu;
	}

	void Put16(std::vector<std::byte> &out, uint16_t value) {
		out.push_back(static_cast<std::byte>(value & 0xff));
		out.push_back(static_cast<std::byte>((value >> 8) & 0xff));
	}

	void Append(std::vector<std::byte> &out, const std::string &text) {
		for (char c : text) out.push_back(static_cast<std::byte>(c));
	}

	void Put32(std::vector<std::byte> &out, uint32_t value) {
		for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<std::byte>((value >> shift) & 0xff));
	}

	// A stored (uncompressed) zip holding one member, built byte by byte.
	std::vector<std::byte> MakeStoredZip(const std::string &name, const std::string &data) {
		std::vector<std::byte> out;
		const uint32_t crc = Crc32(data);
		const uint32_t localOffset = static_cast<uint32_t>(out.size());
		Put32(out, 0x04034b50u);
		Put16(out, 20);
		Put16(out, 0);
		Put16(out, 0); // stored
		Put16(out, 0);
		Put16(out, 0);
		Put32(out, crc);
		Put32(out, static_cast<uint32_t>(data.size()));
		Put32(out, static_cast<uint32_t>(data.size()));
		Put16(out, static_cast<uint16_t>(name.size()));
		Put16(out, 0);
		Append(out, name);
		Append(out, data);
		const uint32_t centralOffset = static_cast<uint32_t>(out.size());
		Put32(out, 0x02014b50u);
		Put16(out, 20);
		Put16(out, 20);
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, 0);
		Put32(out, crc);
		Put32(out, static_cast<uint32_t>(data.size()));
		Put32(out, static_cast<uint32_t>(data.size()));
		Put16(out, static_cast<uint16_t>(name.size()));
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, 0);
		Put32(out, 0);
		Put32(out, localOffset);
		Append(out, name);
		const uint32_t centralSize = static_cast<uint32_t>(out.size() - centralOffset);
		Put32(out, 0x06054b50u);
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, 1);
		Put16(out, 1);
		Put32(out, centralSize);
		Put32(out, centralOffset);
		Put16(out, 0);
		return out;
	}

	fs::path Scratch(const std::string &name) {
		const fs::path dir = fs::temp_directory_path() / ("atomic-installer-test-" + name);
		fs::remove_all(dir);
		fs::create_directories(dir);
		return dir;
	}

	void WriteBytes(const fs::path &path, const std::vector<std::byte> &bytes) {
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	}

	std::string ReadText(const fs::path &path) {
		std::ifstream in(path, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	}
} // namespace

TEST_CASE("sha256 is computed and verified, case-insensitively", "[installer]") {
	const fs::path dir = Scratch("sha256");
	const fs::path file = dir / "hello.txt";
	{
		std::ofstream out(file, std::ios::binary);
		out << "hello";
	}
	std::string hex, error;
	REQUIRE(Sha256File(file, hex, error));
	CHECK(hex == "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824");
	CHECK(VerifySha256(file, hex, error));
	CHECK(VerifySha256(file, "2CF24DBA5FB0A30E26E83B2AC5B9E29E1B161E5C1FA7425E73043362938B9824", error));
	CHECK_FALSE(VerifySha256(file, std::string(64, '0'), error));
	CHECK_FALSE(error.empty());
	fs::remove_all(dir);
}

TEST_CASE("a zip extracts into the destination", "[installer]") {
	const fs::path dir = Scratch("zip-ok");
	const fs::path archive = dir / "component.zip";
	WriteBytes(archive, MakeStoredZip("client/client", "#!/bin/sh\n"));
	std::string error;
	REQUIRE(ExtractArchive(archive, dir / "out", error));
	CHECK(ReadText(dir / "out" / "client" / "client") == "#!/bin/sh\n");
	fs::remove_all(dir);
}

TEST_CASE("a zip member escaping the destination is refused", "[installer]") {
	const fs::path dir = Scratch("zip-escape");
	const fs::path archive = dir / "evil.zip";
	WriteBytes(archive, MakeStoredZip("../evil.txt", "pwned"));
	std::string error;
	CHECK_FALSE(ExtractArchive(archive, dir / "out", error));
	CHECK_FALSE(error.empty());
	CHECK_FALSE(fs::exists(dir / "evil.txt"));
	CHECK_FALSE(fs::exists(dir / "out" / "evil.txt"));

	// Rooted without a drive, which Windows does not call absolute.
	WriteBytes(archive, MakeStoredZip("/atomic-installer-evil.txt", "pwned"));
	CHECK_FALSE(ExtractArchive(archive, dir / "out", error));
	CHECK(error.find("escapes destination") != std::string::npos);
	fs::remove_all(dir);
}

TEST_CASE("an unknown archive format is refused", "[installer]") {
	const fs::path dir = Scratch("unknown-format");
	const fs::path archive = dir / "component.rar";
	WriteBytes(archive, {std::byte{0x52}, std::byte{0x61}});
	std::string error;
	CHECK_FALSE(ExtractArchive(archive, dir / "out", error));
	CHECK_FALSE(error.empty());
	fs::remove_all(dir);
}

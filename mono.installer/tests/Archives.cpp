#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <installer/Archives.hpp>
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
				for (int bit = 0; bit < 8; ++bit)
					crc = (crc & 1) ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
				values[i] = crc;
			}
			return values;
		}();
		uint32_t crc = 0xffffffffu;
		for (unsigned char byte : data)
			crc = table[(crc ^ byte) & 0xff] ^ (crc >> 8);
		return crc ^ 0xffffffffu;
	}

	void Put16(std::vector<std::byte> &out, uint16_t value) {
		out.push_back(static_cast<std::byte>(value & 0xff));
		out.push_back(static_cast<std::byte>((value >> 8) & 0xff));
	}

	void Append(std::vector<std::byte> &out, const std::string &text) {
		for (char c : text)
			out.push_back(static_cast<std::byte>(c));
	}

	void Put32(std::vector<std::byte> &out, uint32_t value) {
		for (int shift = 0; shift < 32; shift += 8)
			out.push_back(static_cast<std::byte>((value >> shift) & 0xff));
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

	struct TarMember {
		std::string Name;
		std::string Data;
		char Type;
		const char *Mode;
	};

	// A tar in a gzip of stored blocks, built byte by byte.
	std::vector<std::byte> MakeTarGz(const std::vector<TarMember> &members) {
		std::string tar;
		for (const TarMember &member : members) {
			std::string header(512, '\0');
			const auto put = [&header](size_t at, const std::string &text) {
				header.replace(at, text.size(), text);
			};
			char size[12];
			std::snprintf(size, sizeof(size), "%011zo", member.Data.size());
			put(0, member.Name.substr(0, 100));
			put(100, member.Mode);
			put(124, size);
			header[156] = member.Type;
			put(257, "ustar");
			tar += header + member.Data + std::string((512 - member.Data.size() % 512) % 512, '\0');
		}
		tar += std::string(1024, '\0');
		std::vector<std::byte> out;
		// The name field is there to be skipped.
		Append(out, std::string("\x1f\x8b\x08\x08\0\0\0\0\0\x03", 10) + "tar" + std::string(1, '\0'));
		for (size_t at = 0; at < tar.size(); at += 60000) {
			const std::string block = tar.substr(at, 60000);
			out.push_back(at + block.size() == tar.size() ? std::byte{1} : std::byte{0});
			Put16(out, static_cast<uint16_t>(block.size()));
			Put16(out, static_cast<uint16_t>(~block.size()));
			Append(out, block);
		}
		Put32(out, Crc32(tar));
		Put32(out, static_cast<uint32_t>(tar.size()));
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

TEST_CASE("a tar.gz keeps its programs programs and its long names whole", "[installer]") {
	const fs::path dir = Scratch("tar-ok");
	const fs::path archive = dir / "component.tar.gz";
	const std::string deep = "client/" + std::string(120, 'a') + "/notes.txt";
	const std::string record = " path=client/renamed.txt\n";
	std::string error;
	WriteBytes(
		archive,
		MakeTarGz({
			{"client/", "", '5', "0000755"},
			{"client/client", std::string(1000, 'x'), '0', "0000755"},
			{"client/VERSION", "0.29.0", '0', "0000644"},
			{"client/empty", "", '0', "0000755"},
			{"././@LongLink", deep + std::string(1, '\0'), 'L', "0000644"},
			{deep.substr(0, 100), "deep", '0', "0000644"},
			{"PaxHeader", std::to_string(record.size() + 2) + record, 'x', "0000644"},
			{"client/short.txt", "renamed", '0', "0000644"},
		})
	);
	const bool extracted = ExtractArchive(archive, dir / "out", error);
	INFO(error);
	REQUIRE(extracted);
	CHECK(ReadText(dir / "out" / "client" / "client") == std::string(1000, 'x'));
	CHECK(ReadText(dir / "out" / deep) == "deep");
	CHECK(ReadText(dir / "out" / "client" / "renamed.txt") == "renamed");
	CHECK_FALSE(fs::exists(dir / "out" / "client" / "short.txt"));
#if !defined(_WIN32)
	const auto isProgram = [&](const char *name) {
		return (fs::status(dir / "out" / "client" / name).permissions() & fs::perms::owner_exec) !=
			   fs::perms::none;
	};
	CHECK(isProgram("client"));
	CHECK(isProgram("empty"));
	CHECK_FALSE(isProgram("VERSION"));
#endif
	fs::remove_all(dir);
}

TEST_CASE("a tar.gz that is cut, links or leaves its folder is refused", "[installer]") {
	const fs::path dir = Scratch("tar-bad");
	const fs::path archive = dir / "component.tar.gz";
	std::string error;
	WriteBytes(archive, MakeTarGz({{"../evil.txt", "pwned", '0', "0000644"}}));
	CHECK_FALSE(ExtractArchive(archive, dir / "out", error));
	CHECK(error.find("escapes destination") != std::string::npos);
	CHECK_FALSE(fs::exists(dir / "evil.txt"));

	WriteBytes(archive, MakeTarGz({{"client/link", "", '2', "0000777"}}));
	CHECK_FALSE(ExtractArchive(archive, dir / "out", error));
	CHECK(error.find("refused") != std::string::npos);

	std::vector<std::byte> whole = MakeTarGz({{"client/client", std::string(5000, 'x'), '0', "0000755"}});
	whole.resize(whole.size() / 2);
	WriteBytes(archive, whole);
	CHECK_FALSE(ExtractArchive(archive, dir / "out", error));
	CHECK(error.find("cut short") != std::string::npos);

	WriteBytes(archive, std::vector<std::byte>(600, std::byte{7}));
	CHECK_FALSE(ExtractArchive(archive, dir / "out", error));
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

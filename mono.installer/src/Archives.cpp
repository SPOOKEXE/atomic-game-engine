#include <installer/Archives.hpp>

#include <cryptopp/sha.h>
#include <miniz.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <vector>

namespace installer {
	namespace {

		bool SafeMember(const std::filesystem::path &name) {
			// Not `is_absolute`: on Windows `C:x` and `/x` are relative, and joining
			// either onto the destination still leaves it.
			if (name.has_root_path()) return false;
			for (const std::filesystem::path &part : name) {
				if (part == "..") return false;
			}
			return true;
		}

		bool WriteFile(const std::filesystem::path &target, const std::byte *data, size_t size,
					   std::string &error) {
			std::error_code ignored;
			std::filesystem::create_directories(target.parent_path(), ignored);
			std::ofstream out(target, std::ios::binary | std::ios::trunc);
			if (!out) {
				error = "cannot write " + target.string();
				return false;
			}
			out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
			return static_cast<bool>(out);
		}

		bool ExtractZip(const std::filesystem::path &archive, const std::filesystem::path &dest, std::string &error) {
			mz_zip_archive zip{};
			// miniz reads its file names as UTF-8 on every platform.
			const std::u8string name = archive.u8string();
			if (!mz_zip_reader_init_file(&zip, reinterpret_cast<const char *>(name.c_str()), 0)) {
				error = "cannot open zip archive " + archive.string();
				return false;
			}
			const int count = mz_zip_reader_get_num_files(&zip);
			bool ok = count >= 0;
			for (int index = 0; ok && index < count; ++index) {
				mz_zip_archive_file_stat stat{};
				if (!mz_zip_reader_file_stat(&zip, index, &stat)) {
					ok = false;
					break;
				}
				if (stat.m_is_directory) continue;
				const std::filesystem::path member(stat.m_filename);
				if (!SafeMember(member)) {
					error = std::string("zip member escapes destination: ") + stat.m_filename;
					ok = false;
					break;
				}
				std::vector<std::byte> data(static_cast<size_t>(stat.m_uncomp_size));
				if (!mz_zip_reader_extract_to_mem(&zip, index, data.data(), data.size(), 0)) {
					error = std::string("cannot extract zip member ") + stat.m_filename;
					ok = false;
					break;
				}
				if (!WriteFile(dest / member, data.data(), data.size(), error)) ok = false;
			}
			mz_zip_reader_end(&zip);
			return ok;
		}

		// Gunzip one member stream through raw deflate. Returns the tar bytes.
		bool Gunzip(const std::vector<std::byte> &input, std::vector<std::byte> &output, std::string &error) {
			if (input.size() < 18 || input[0] != std::byte{0x1f} || input[1] != std::byte{0x8b}) {
				error = "not a gzip stream";
				return false;
			}
			size_t offset = 10;
			const unsigned flags = std::to_integer<unsigned>(input[3]);
			if (flags & 0x04) { // FEXTRA
				if (offset + 2 > input.size()) {
					error = "truncated gzip extra field";
					return false;
				}
				offset += 2 + (std::to_integer<size_t>(input[offset]) |
							   (std::to_integer<size_t>(input[offset + 1]) << 8));
			}
			if (flags & 0x08) { // FNAME
				while (offset < input.size() && input[offset] != std::byte{0}) ++offset;
				++offset;
			}
			if (flags & 0x10) { // FCOMMENT
				while (offset < input.size() && input[offset] != std::byte{0}) ++offset;
				++offset;
			}
			if (flags & 0x02) offset += 2; // FHCRC
			if (offset >= input.size()) {
				error = "truncated gzip header";
				return false;
			}
			mz_stream stream{};
			if (mz_inflateInit2(&stream, -15) != MZ_OK) {
				error = "cannot start decompression";
				return false;
			}
			stream.next_in = reinterpret_cast<const unsigned char *>(input.data() + offset);
			stream.avail_in = static_cast<mz_uint>(input.size() - offset);
			std::vector<std::byte> chunk(64 * 1024);
			int result = MZ_OK;
			while (result != MZ_STREAM_END) {
				stream.next_out = reinterpret_cast<unsigned char *>(chunk.data());
				stream.avail_out = static_cast<mz_uint>(chunk.size());
				result = mz_inflate(&stream, MZ_NO_FLUSH);
				const size_t produced = chunk.size() - stream.avail_out;
				output.insert(output.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(produced));
				if (result != MZ_OK && result != MZ_STREAM_END) {
					mz_inflateEnd(&stream);
					error = "gzip stream is corrupt";
					return false;
				}
				if (stream.avail_in == 0 && result != MZ_STREAM_END) {
					mz_inflateEnd(&stream);
					error = "gzip stream ended early";
					return false;
				}
			}
			mz_inflateEnd(&stream);
			return true;
		}

		uint64_t Octal(const std::byte *field, size_t width) {
			uint64_t value = 0;
			for (size_t i = 0; i < width; ++i) {
				const char digit = std::to_integer<char>(field[i]);
				if (digit == '\0' || digit == ' ') continue;
				if (digit < '0' || digit > '7') return 0;
				value = value * 8 + static_cast<uint64_t>(digit - '0');
			}
			return value;
		}

		bool ExtractTar(const std::vector<std::byte> &tar, const std::filesystem::path &dest, std::string &error) {
			size_t offset = 0;
			while (offset + 512 <= tar.size()) {
				const std::byte *header = tar.data() + offset;
				bool blank = true;
				for (size_t i = 0; i < 512; ++i) {
					if (header[i] != std::byte{0}) {
						blank = false;
						break;
					}
				}
				if (blank) break;
				std::string name(reinterpret_cast<const char *>(header), 100);
				name.resize(std::min(name.find('\0'), name.size()));
				if (std::memcmp(header + 257, "ustar", 5) == 0) {
					std::string prefix(reinterpret_cast<const char *>(header + 345), 155);
					prefix.resize(std::min(prefix.find('\0'), prefix.size()));
					if (!prefix.empty()) name = prefix + "/" + name;
				}
				const uint64_t size = Octal(header + 124, 12);
				const char type = std::to_integer<char>(header[156]);
				offset += 512;
				if (type == '1' || type == '2') {
					error = "tar link member refused: " + name;
					return false;
				}
				const std::filesystem::path member(name);
				if (!SafeMember(member)) {
					error = "tar member escapes destination: " + name;
					return false;
				}
				if (type == '5') {
					std::error_code ignored;
					std::filesystem::create_directories(dest / member, ignored);
				} else {
					if (offset + size > tar.size()) {
						error = "truncated tar member: " + name;
						return false;
					}
					if (!WriteFile(dest / member, tar.data() + offset, static_cast<size_t>(size), error)) return false;
				}
				offset += static_cast<size_t>((size + 511) / 512) * 512;
			}
			return true;
		}

	} // namespace

	bool Sha256File(const std::filesystem::path &path, std::string &hex, std::string &error) {
		std::ifstream in(path, std::ios::binary);
		if (!in) {
			error = "cannot read " + path.string();
			return false;
		}
		CryptoPP::SHA256 hash;
		std::array<std::byte, 64 * 1024> buffer{};
		while (in) {
			in.read(reinterpret_cast<char *>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
			const std::streamsize got = in.gcount();
			if (got > 0) hash.Update(reinterpret_cast<const unsigned char *>(buffer.data()),
									 static_cast<size_t>(got));
		}
		std::array<unsigned char, CryptoPP::SHA256::DIGESTSIZE> digest{};
		hash.Final(digest.data());
		static constexpr char Digits[] = "0123456789abcdef";
		hex.clear();
		for (unsigned char byte : digest) {
			hex.push_back(Digits[byte >> 4]);
			hex.push_back(Digits[byte & 0x0f]);
		}
		return true;
	}

	bool VerifySha256(const std::filesystem::path &path, const std::string &expected, std::string &error) {
		std::string actual;
		if (!Sha256File(path, actual, error)) return false;
		std::string wanted(expected);
		std::transform(wanted.begin(), wanted.end(), wanted.begin(),
					   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (actual != wanted) {
			error = "SHA-256 mismatch for " + path.filename().string() + ": expected " + wanted + ", got " + actual;
			return false;
		}
		return true;
	}

	bool ExtractArchive(const std::filesystem::path &archive, const std::filesystem::path &dest, std::string &error) {
		std::error_code ignored;
		std::filesystem::create_directories(dest, ignored);
		if (archive.extension() == ".zip") {
			return ExtractZip(archive, dest, error);
		}
		const std::string name = archive.filename().string();
		if (name.ends_with(".tar.gz") || name.ends_with(".tgz")) {
			std::ifstream in(archive, std::ios::binary);
			if (!in) {
				error = "cannot read " + archive.string();
				return false;
			}
			std::vector<std::byte> input;
			std::array<char, 64 * 1024> buffer{};
			while (in) {
				in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
				const std::streamsize got = in.gcount();
				for (std::streamsize i = 0; i < got; ++i) {
					input.push_back(static_cast<std::byte>(buffer[static_cast<size_t>(i)]));
				}
			}
			std::vector<std::byte> tar;
			if (!Gunzip(input, tar, error)) return false;
			return ExtractTar(tar, dest, error);
		}
		error = "unsupported archive format: " + archive.string();
		return false;
	}
}

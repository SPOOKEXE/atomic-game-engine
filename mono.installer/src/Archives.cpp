#include <algorithm>
#include <array>
#include <cctype>
#include <cryptopp/sha.h>
#include <cstring>
#include <fstream>
#include <installer/Archives.hpp>
#include <miniz.h>
#include <string>
#include <system_error>
#include <utility>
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

		// Writes what miniz inflated to the `std::ofstream` behind `opaque`.
		size_t WriteZipPart(void *opaque, mz_uint64, const void *data, size_t size) {
			auto &out = *static_cast<std::ofstream *>(opaque);
			out.write(static_cast<const char *>(data), static_cast<std::streamsize>(size));
			return out ? size : 0;
		}

		bool ExtractZip(
			const std::filesystem::path &archive, const std::filesystem::path &dest, std::string &error
		) {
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
				std::error_code ignored;
				std::filesystem::create_directories((dest / member).parent_path(), ignored);
				std::ofstream out(dest / member, std::ios::binary | std::ios::trunc);
				const bool extracted = static_cast<bool>(out) &&
									   mz_zip_reader_extract_to_callback(&zip, index, WriteZipPart, &out, 0);
				out.close();
				if (!extracted || !out) {
					error = std::string("cannot extract zip member ") + stat.m_filename;
					ok = false;
				}
			}
			mz_zip_reader_end(&zip);
			return ok;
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

		// The text of a fixed-width header field, which ends at a zero or at its width.
		std::string Field(const std::byte *field, size_t width) {
			std::string text(reinterpret_cast<const char *>(field), width);
			text.resize(std::min(text.find('\0'), text.size()));
			return text;
		}

		// Writes a tar to disk while it arrives, holding one block of it at most.
		class TarWriter {
		  public:
			explicit TarWriter(std::filesystem::path destination) : Destination(std::move(destination)) {}

			// Takes the next bytes. Returns false and fills `error` on a member that
			// may not be written, and then takes no more.
			bool Write(const std::byte *data, size_t size, std::string &error) {
				while (size > 0 && !Ended) {
					if (Remaining > 0) {
						const size_t part = static_cast<size_t>(std::min<uint64_t>(Remaining, size));
						if (!WriteBody(data, part, error)) return false;
						data += part;
						size -= part;
						continue;
					}
					if (Padding > 0) {
						const size_t part = std::min(Padding, size);
						Padding -= part;
						data += part;
						size -= part;
						continue;
					}
					const size_t part = std::min(Block.size() - Filled, size);
					std::memcpy(Block.data() + Filled, data, part);
					Filled += part;
					data += part;
					size -= part;
					if (Filled < Block.size()) return true;
					Filled = 0;
					if (!Begin(error)) return false;
				}
				return true;
			}

			// Whether the tar stopped between members rather than inside one.
			bool IsWhole() const {
				return Ended || (Remaining == 0 && Filled == 0);
			}

		  private:
			// What the bytes of the current member are for.
			enum class Body { File, LongName, Records, Skipped };

			bool Begin(std::string &error) {
				const std::byte *header = Block.data();
				if (std::all_of(Block.begin(), Block.end(), [](std::byte byte) {
						return byte == std::byte{0};
					})) {
					Ended = true;
					return true;
				}
				std::string name = Field(header, 100);
				if (std::memcmp(header + 257, "ustar", 5) == 0) {
					const std::string prefix = Field(header + 345, 155);
					if (!prefix.empty()) name = prefix + "/" + name;
				}
				Remaining = Octal(header + 124, 12);
				Padding = static_cast<size_t>((512 - Remaining % 512) % 512);
				const char type = std::to_integer<char>(header[156]);
				// A name too long for the fields above comes in a member of its own
				// ahead of the one it names: `L` from GNU tar, `x` from the others.
				if (type == 'L' || type == 'x') {
					Kind = type == 'L' ? Body::LongName : Body::Records;
					Text.clear();
					return true;
				}
				if (type == 'g') {
					Kind = Body::Skipped;
					return true;
				}
				if (!LongName.empty()) name = std::exchange(LongName, {});
				if (type != '0' && type != '\0' && type != '5') {
					error = "tar link or device refused: " + name;
					return false;
				}
				const std::filesystem::path member(name);
				if (!SafeMember(member)) {
					error = "tar member escapes destination: " + name;
					return false;
				}
				const std::filesystem::path target = Destination / member;
				std::error_code ignored;
				if (type == '5') {
					Kind = Body::Skipped;
					std::filesystem::create_directories(target, ignored);
					return true;
				}
				Kind = Body::File;
				std::filesystem::create_directories(target.parent_path(), ignored);
				Out.open(target, std::ios::binary | std::ios::trunc);
				Name = target;
				// Without it a program that was installed cannot be started.
				IsProgram = (Octal(header + 100, 8) & 0111) != 0;
				return Remaining > 0 || Finish(error);
			}

			bool WriteBody(const std::byte *data, size_t size, std::string &error) {
				Remaining -= size;
				const char *bytes = reinterpret_cast<const char *>(data);
				if (Kind == Body::LongName || Kind == Body::Records) {
					if (Text.size() + size > 64 * 1024) {
						error = "tar member name is too long";
						return false;
					}
					Text.append(bytes, size);
					if (Remaining == 0)
						LongName = Kind == Body::Records ? PathRecord(Text) : Text.substr(0, Text.find('\0'));
				} else if (Kind == Body::File) {
					Out.write(bytes, static_cast<std::streamsize>(size));
					if (Remaining == 0) return Finish(error);
				}
				return true;
			}

			// The `path` among `<length> <key>=<value>` lines, or empty.
			static std::string PathRecord(const std::string &records) {
				size_t start = 0;
				while (start < records.size()) {
					const size_t end = std::min(records.find('\n', start), records.size());
					const std::string line = records.substr(start, end - start);
					const size_t key = line.find(' ') + 1;
					if (line.compare(key, 5, "path=") == 0) return line.substr(key + 5);
					start = end + 1;
				}
				return {};
			}

			bool Finish(std::string &error) {
				Out.close();
				if (!Out) {
					error = "cannot write " + Name.string() + ". Is the disk full?";
					return false;
				}
				if (!IsProgram) return true;
				std::error_code failure;
				using std::filesystem::perms;
				std::filesystem::permissions(
					Name,
					perms::owner_exec | perms::group_exec | perms::others_exec,
					std::filesystem::perm_options::add,
					failure
				);
				if (failure) error = "cannot make " + Name.string() + " a program: " + failure.message();
				return !failure;
			}

			std::filesystem::path Destination;
			std::array<std::byte, 512> Block{};
			size_t Filled = 0;
			uint64_t Remaining = 0;
			size_t Padding = 0;
			Body Kind = Body::Skipped;
			// The body of a name member while it arrives, and the name it gave.
			std::string Text;
			std::string LongName;
			std::filesystem::path Name;
			std::ofstream Out;
			bool IsProgram = false;
			bool Ended = false;
		};

		// The size of the gzip header at the start of `input`, or zero when it is none.
		size_t GzipHeaderSize(const std::vector<std::byte> &input) {
			if (input.size() < 18 || input[0] != std::byte{0x1f} || input[1] != std::byte{0x8b}) return 0;
			size_t offset = 10;
			const unsigned flags = std::to_integer<unsigned>(input[3]);
			if (flags & 0x04) { // FEXTRA
				offset += 2 + (std::to_integer<size_t>(input[offset]) |
							   (std::to_integer<size_t>(input[offset + 1]) << 8));
			}
			for (const unsigned text : {0x08u, 0x10u}) { // FNAME, FCOMMENT
				if ((flags & text) == 0) continue;
				while (offset < input.size() && input[offset] != std::byte{0})
					++offset;
				++offset;
			}
			if (flags & 0x02) offset += 2; // FHCRC
			return offset < input.size() ? offset : 0;
		}

		bool ExtractTarGz(
			const std::filesystem::path &archive, const std::filesystem::path &dest, std::string &error
		) {
			std::ifstream in(archive, std::ios::binary);
			if (!in) {
				error = "cannot read " + archive.string();
				return false;
			}
			std::vector<std::byte> input(256 * 1024);
			const auto refill = [&in, &input] {
				in.read(reinterpret_cast<char *>(input.data()), static_cast<std::streamsize>(input.size()));
				return static_cast<size_t>(in.gcount());
			};
			size_t held = refill();
			input.resize(held);
			const size_t start = GzipHeaderSize(input);
			if (start == 0) {
				error = "not a gzip archive: " + archive.filename().string();
				return false;
			}
			mz_stream stream{};
			if (mz_inflateInit2(&stream, -15) != MZ_OK) {
				error = "cannot start decompression";
				return false;
			}
			stream.next_in = reinterpret_cast<const unsigned char *>(input.data() + start);
			stream.avail_in = static_cast<mz_uint>(held - start);
			std::vector<std::byte> chunk(256 * 1024);
			TarWriter tar(dest);
			int result = MZ_OK;
			bool ok = true;
			while (ok && result != MZ_STREAM_END) {
				if (stream.avail_in == 0) {
					held = refill();
					stream.next_in = reinterpret_cast<const unsigned char *>(input.data());
					stream.avail_in = static_cast<mz_uint>(held);
				}
				stream.next_out = reinterpret_cast<unsigned char *>(chunk.data());
				stream.avail_out = static_cast<mz_uint>(chunk.size());
				result = mz_inflate(&stream, MZ_NO_FLUSH);
				const size_t produced = chunk.size() - stream.avail_out;
				ok = tar.Write(chunk.data(), produced, error);
				if (ok && result != MZ_STREAM_END && (result != MZ_OK || (held == 0 && produced == 0))) {
					error = archive.filename().string() + " is damaged or cut short";
					ok = false;
				}
			}
			mz_inflateEnd(&stream);
			if (ok && !tar.IsWhole()) {
				error = archive.filename().string() + " is cut short";
				ok = false;
			}
			return ok;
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
			if (got > 0)
				hash.Update(reinterpret_cast<const unsigned char *>(buffer.data()), static_cast<size_t>(got));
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
		std::transform(wanted.begin(), wanted.end(), wanted.begin(), [](unsigned char c) {
			return static_cast<char>(std::tolower(c));
		});
		if (actual != wanted) {
			error = "SHA-256 mismatch for " + path.filename().string() + ": expected " + wanted + ", got " +
					actual;
			return false;
		}
		return true;
	}

	bool ExtractArchive(
		const std::filesystem::path &archive, const std::filesystem::path &dest, std::string &error
	) {
		std::error_code ignored;
		std::filesystem::create_directories(dest, ignored);
		if (archive.extension() == ".zip") {
			return ExtractZip(archive, dest, error);
		}
		const std::string name = archive.filename().string();
		if (name.ends_with(".tar.gz") || name.ends_with(".tgz")) {
			return ExtractTarGz(archive, dest, error);
		}
		error = "unsupported archive format: " + archive.string();
		return false;
	}
}

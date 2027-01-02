#include <engine/assets/Bundle.hpp>
#include <engine/assets/ContentHash.hpp>
#include <engine/assets/LocalStore.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <miniz.h>
#include <random>
#include <string>
#include <system_error>
#include <utility>

namespace engine::assets {
	namespace {
		// How long the files of a version nobody starts any more are kept.
		constexpr auto KEPT = std::chrono::hours(24 * 30);

		// An index over a zip archive in memory. Reading touches no shared state, so any
		// number of threads may read at once.
		class Archive {
		  public:
			struct Entry {
				size_t Offset = 0;
				size_t Stored = 0;
				size_t Size = 0;
				uint32_t Checksum = 0;
				bool Deflated = false;
			};

			// Nothing when it is no archive, or one that uses what `cmake -E tar` never writes.
			static std::optional<Archive> Open(std::span<const std::byte> bytes) {
				Archive archive;
				archive.Bytes = bytes;
				mz_zip_archive zip{};
				if (!mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0)) return std::nullopt;
				const bool read = archive.Index(zip);
				mz_zip_reader_end(&zip);
				if (!read) return std::nullopt;
				return archive;
			}

			const std::map<std::string, Entry, std::less<>> &All() const {
				return Entries;
			}

			// The same for the same files. The archive's own bytes are not: a zip also stores when
			// each file was last read.
			std::string Version() const {
				std::string listed;
				for (const auto &[name, entry] : Entries)
					listed += name + '\n' + std::to_string(entry.Size) + ' ' +
							  std::to_string(entry.Checksum) + '\n';
				return Hasher::Of(std::as_bytes(std::span(listed))).ToHex().substr(0, 16);
			}

			std::optional<std::vector<std::byte>> Read(const Entry &entry) const {
				const std::span<const std::byte> stored = Bytes.subspan(entry.Offset, entry.Stored);
				if (!entry.Deflated) return std::vector<std::byte>(stored.begin(), stored.end());
				std::vector<std::byte> out(entry.Size);
				if (tinfl_decompress_mem_to_mem(out.data(), out.size(), stored.data(), stored.size(), 0) !=
					out.size())
					return std::nullopt;
				return out;
			}

		  private:
			bool Index(mz_zip_archive &zip) {
				// A local header is 30 bytes, then the name and the extra field, whose lengths
				// stand at 26 and 28. The central directory does not repeat the second one.
				constexpr size_t HEADER = 30;
				const auto word = [&](size_t at) {
					return std::to_integer<size_t>(Bytes[at]) | std::to_integer<size_t>(Bytes[at + 1]) << 8;
				};
				for (mz_uint index = 0; index < mz_zip_reader_get_num_files(&zip); ++index) {
					mz_zip_archive_file_stat stat;
					if (!mz_zip_reader_file_stat(&zip, index, &stat)) return false;
					if (stat.m_is_directory) continue;
					const auto header = static_cast<size_t>(stat.m_local_header_ofs);
					if (header > Bytes.size() || Bytes.size() - header < HEADER) return false;
					Entry entry;
					entry.Offset = header + HEADER + word(header + 26) + word(header + 28);
					entry.Stored = static_cast<size_t>(stat.m_comp_size);
					entry.Size = static_cast<size_t>(stat.m_uncomp_size);
					entry.Checksum = stat.m_crc32;
					entry.Deflated = stat.m_method == MZ_DEFLATED;
					if (!stat.m_is_supported || (!entry.Deflated && entry.Stored != entry.Size) ||
						entry.Offset > Bytes.size() || Bytes.size() - entry.Offset < entry.Stored)
						return false;
					Entries.emplace(stat.m_filename, entry);
				}
				return true;
			}

			std::span<const std::byte> Bytes;
			std::map<std::string, Entry, std::less<>> Entries;
		};

		// Set once as the program starts and never cleared: a loader thread may still read.
		std::shared_ptr<const Archive> &OpenDemos() {
			static std::shared_ptr<const Archive> demos;
			return demos;
		}

		// Set and kept like the archive.
		RemoteDemos &OpenRemote() {
			static RemoteDemos remote;
			return remote;
		}

		// Beside the file and moved into place, so that another program that starts at the
		// same moment never reads half of one.
		bool WriteWhole(const std::filesystem::path &path, const std::vector<std::byte> &bytes) {
			static const uint32_t process = std::random_device{}();
			static std::atomic<uint64_t> serial{0};
			std::error_code failure;
			std::filesystem::create_directories(path.parent_path(), failure);
			std::filesystem::path staging = path;
			staging += "." + std::to_string(process) + "-" + std::to_string(++serial) + ".partial";
			{
				std::ofstream file(staging, std::ios::binary | std::ios::trunc);
				file.write(
					reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())
				);
				file.close();
				if (!file) failure = std::make_error_code(std::errc::io_error);
			}
			if (!failure) std::filesystem::rename(staging, path, failure);
			if (!failure) return true;
			std::error_code ignored;
			std::filesystem::remove(staging, ignored);
			// Windows refuses to replace a file that another program has open. That program
			// unpacked the same version, so what is there is what was to be written.
			const uintmax_t size = std::filesystem::file_size(path, ignored);
			return !ignored && size == bytes.size();
		}

		bool Unpack(const Archive &archive, const std::filesystem::path &folder) {
			size_t written = 0;
			for (const auto &[name, entry] : archive.All()) {
				const std::filesystem::path path = folder / std::u8string(name.begin(), name.end());
				std::error_code absent;
				if (std::filesystem::file_size(path, absent) == entry.Size && !absent) continue;
				const auto bytes = archive.Read(entry);
				if (!bytes || !WriteWhole(path, *bytes)) {
					ENGINE_WARN("could not unpack {} into {}", name, folder.string());
					return false;
				}
				++written;
			}
			if (written > 0)
				ENGINE_INFO("unpacked {} files of this program into {}", written, folder.string());
			return true;
		}

		// Removes the versions that were started longest ago, and says that this one was now.
		void Tidy(const std::filesystem::path &root, const std::filesystem::path &used) {
			const auto now = std::filesystem::file_time_type::clock::now();
			std::error_code ignored;
			std::filesystem::last_write_time(used, now, ignored);
			for (std::filesystem::directory_iterator entry(root, ignored), end; entry != end && !ignored;
				 entry.increment(ignored)) {
				std::error_code failure;
				const auto started = std::filesystem::last_write_time(entry->path(), failure);
				if (failure || entry->path() == used || now - started < KEPT) continue;
				std::filesystem::remove_all(entry->path(), failure);
			}
		}
	}

	std::filesystem::path BundleFolder() {
		return DefaultLocalPaths().Root.parent_path() / "program-files";
	}

	std::filesystem::path OpenBundle(const BundleArchives &bundle, const std::filesystem::path &root) {
		if (!bundle.Demos.empty()) {
			if (auto demos = Archive::Open(bundle.Demos))
				OpenDemos() = std::make_shared<const Archive>(std::move(*demos));
			else
				ENGINE_ERROR("the demo assets inside this program cannot be read");
		}
		if (bundle.Remote.Has != nullptr) OpenRemote() = bundle.Remote;
		if (bundle.Files.empty()) return {};
		const auto files = Archive::Open(bundle.Files);
		if (!files) {
			ENGINE_ERROR("the files inside this program cannot be read");
			return {};
		}

		// Named by its content, so two versions, or two builds of one, never share a folder.
		const std::string version = files->Version();
		std::error_code failure;
		std::vector<std::filesystem::path> places{root.empty() ? BundleFolder() : root};
		// A home that cannot be written, as a service has, still leaves a program that runs.
		if (const auto temporary = std::filesystem::temp_directory_path(failure); !failure)
			places.push_back(temporary / "atomic-game-engine" / "program-files");
		for (const std::filesystem::path &place : places) {
			const std::filesystem::path folder = place / version;
			if (!Unpack(*files, folder)) continue;
			Tidy(place, folder);
			core::Paths::SetAssetsOverride(folder);
			return folder;
		}
		ENGINE_ERROR("the files inside this program could be unpacked nowhere");
		return {};
	}

	bool HasBundledDemo(std::string_view name) {
		const std::shared_ptr<const Archive> &demos = OpenDemos();
		if (demos != nullptr && demos->All().contains(name)) return true;
		return OpenRemote().Has != nullptr && OpenRemote().Has(name);
	}

	std::optional<std::vector<std::byte>> ReadBundledDemo(std::string_view name) {
		const std::shared_ptr<const Archive> &demos = OpenDemos();
		if (demos != nullptr)
			if (const auto found = demos->All().find(name); found != demos->All().end())
				return demos->Read(found->second);
		return HasBundledDemo(name) ? OpenRemote().Read(name) : std::nullopt;
	}
}

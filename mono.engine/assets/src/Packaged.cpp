#include <engine/assets/Bundle.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/core/Paths.hpp>

#include <algorithm>
#include <fstream>
#include <string>
#include <system_error>

namespace engine::assets {
	namespace {
		// Whether every part of the name is an ordinary file name on every system
		// this runs on. That refuses `..`, an absolute path, a drive and a stream.
		// Plain ASCII only, because a system may refuse to convert anything else.
		bool StaysInside(std::string_view name) {
			const bool plain = std::ranges::all_of(name, [](char letter) {
				return letter >= 0x20 && letter < 0x7f && letter != '\\' && letter != ':';
			});
			if (!plain) return false;
			for (size_t start = 0; start <= name.size();) {
				const size_t end = std::min(name.find('/', start), name.size());
				const std::string_view part = name.substr(start, end - start);
				if (part.empty() || part.front() == '.') return false;
				start = end + 1;
			}
			return true;
		}

		std::optional<std::filesystem::path>
		FileOf(const std::filesystem::path &root, std::string_view name) {
			std::filesystem::path path = root / std::string(name);
			std::error_code error;
			if (!std::filesystem::is_regular_file(path, error)) return std::nullopt;
			return path;
		}

		// The name of a file inside a program that ships as one file. `PackagedRoot` answers
		// the assets folder there, so any other root was a folder somebody named.
		std::optional<std::string>
		BundledName(const std::filesystem::path &root, std::string_view name, DeliveryProfile profile) {
			if (root != core::Paths::Assets() || !IsPackagedName(name) || !StaysInside(name))
				return std::nullopt;
			if (profile != DeliveryProfile::Base && SplitVariant(name).Profile == DeliveryProfile::Base)
				if (std::string variant = VariantName(profile, name); HasBundledDemo(variant)) return variant;
			if (!HasBundledDemo(name)) return std::nullopt;
			return std::string(name);
		}
	}

	bool IsPackagedName(std::string_view name) {
		return SplitVariant(name).Name.starts_with(PACKAGED_PREFIX);
	}

	std::filesystem::path PackagedRoot() {
		std::error_code error;
		if (std::filesystem::is_directory(core::Paths::Assets() / PACKAGED_PREFIX, error))
			return core::Paths::Assets();
		// Beside the running program, so a single-component install is
		// self-contained: its archive carries `assets/demoassets` in its own
		// directory rather than beside the other programs it may not have.
		std::filesystem::path local = core::Paths::Base() / "assets";
		if (std::filesystem::is_directory(local / PACKAGED_PREFIX, error)) return local;
		std::filesystem::path staged = core::Paths::Base().parent_path() / "assets";
		return std::filesystem::is_directory(staged / PACKAGED_PREFIX, error) ? staged
																			  : core::Paths::Assets();
	}

	std::optional<std::filesystem::path>
	FindPackaged(const std::filesystem::path &root, std::string_view name, DeliveryProfile profile) {
		if (root.empty() || !IsPackagedName(name) || !StaysInside(name)) return std::nullopt;
		if (profile != DeliveryProfile::Base && SplitVariant(name).Profile == DeliveryProfile::Base)
			if (auto variant = FileOf(root, VariantName(profile, name))) return variant;
		return FileOf(root, name);
	}

	bool HasPackaged(const std::filesystem::path &root, std::string_view name, DeliveryProfile profile) {
		return FindPackaged(root, name, profile) || BundledName(root, name, profile);
	}

	std::optional<std::vector<std::byte>>
	ReadPackaged(const std::filesystem::path &root, std::string_view name, DeliveryProfile profile) {
		const std::optional<std::filesystem::path> path = FindPackaged(root, name, profile);
		if (!path) {
			const std::optional<std::string> bundled = BundledName(root, name, profile);
			return bundled ? ReadBundledDemo(*bundled) : std::nullopt;
		}
		std::error_code error;
		const uintmax_t size = std::filesystem::file_size(*path, error);
		if (error) return std::nullopt;
		std::vector<std::byte> bytes(static_cast<size_t>(size));
		std::ifstream input(*path, std::ios::binary);
		input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		if (!input || static_cast<uintmax_t>(input.gcount()) != size) return std::nullopt;
		return bytes;
	}
}

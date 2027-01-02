#include <engine/net/Endpoint.hpp>

#include <cstdlib>
#include <fstream>
#include <launcher/AddressBook.hpp>
#include <nlohmann/json.hpp>
#include <system_error>

namespace launcher {
	namespace {
		bool ValidAddress(const std::string &address) {
			return engine::net::Endpoint::Parse(address).has_value();
		}

		std::filesystem::path HomeDirectory() {
#if defined(_WIN32)
			// arch-waiver environment-read: the user's home folder
			if (const char *home = std::getenv("USERPROFILE"); home != nullptr && *home != '\0') {
				return std::filesystem::path(home);
			}
#else
			// arch-waiver environment-read: the user's home folder
			if (const char *home = std::getenv("HOME"); home != nullptr && *home != '\0') {
				return std::filesystem::path(home);
			}
#endif
			return {};
		}
	}

	bool AddressBook::Add(std::string name, std::string address) {
		if (!ValidAddress(address)) {
			return false;
		}
		for (AddressEntry &entry : Rows) {
			if (entry.Address == address) {
				if (!name.empty() && entry.Name != name) {
					entry.Name = std::move(name);
					return true;
				}
				return false;
			}
		}
		Rows.push_back(AddressEntry{.Name = std::move(name), .Address = std::move(address)});
		return true;
	}

	bool AddressBook::Remove(size_t index) {
		if (index >= Rows.size()) {
			return false;
		}
		Rows.erase(Rows.begin() + static_cast<std::ptrdiff_t>(index));
		return true;
	}

	AddressBook AddressBook::Load(const std::filesystem::path &path) {
		AddressBook book;
		std::ifstream input(path);
		if (!input) {
			return book;
		}
		try {
			const nlohmann::json document = nlohmann::json::parse(input);
			if (!document.is_array()) {
				return book;
			}
			for (const nlohmann::json &entry : document) {
				if (!entry.is_object() || !entry.contains("address") || !entry["address"].is_string()) {
					continue;
				}
				const std::string name = entry.contains("name") && entry["name"].is_string()
											 ? entry["name"].get<std::string>()
											 : std::string();
				book.Add(name, entry["address"].get<std::string>());
			}
		} catch (...) {
			// A malformed book is an empty book. See the header.
			return AddressBook{};
		}
		return book;
	}

	bool AddressBook::Save(const std::filesystem::path &path) const {
		nlohmann::json document = nlohmann::json::array();
		for (const AddressEntry &entry : Rows) {
			document.push_back({{"name", entry.Name}, {"address", entry.Address}});
		}
		std::error_code error;
		if (!path.parent_path().empty()) {
			std::filesystem::create_directories(path.parent_path(), error);
			if (error) {
				return false;
			}
		}
		// Write beside the destination and rename, so a crash mid-write
		// leaves the previous book rather than a half-written one.
		const std::filesystem::path temporary = path.string() + ".tmp";
		{
			std::ofstream output(temporary, std::ios::trunc);
			if (!output) {
				return false;
			}
			output << document.dump(2) << '\n';
			output.flush();
			if (!output) {
				std::filesystem::remove(temporary, error);
				return false;
			}
		}
		std::filesystem::rename(temporary, path, error);
		if (error) {
			std::filesystem::remove(temporary, error);
			return false;
		}
		return true;
	}

	std::filesystem::path AddressBook::DefaultPath() {
		const std::filesystem::path home = HomeDirectory();
		return home.empty() ? std::filesystem::path{} : home / ".atomic" / "address-book.json";
	}
}

#include <fstream>
#include <installer/Archives.hpp>
#include <installer/Catalogue.hpp>
#include <installer/Installer.hpp>
#include <nlohmann/json.hpp>
#include <set>
#include <system_error>

namespace installer {
	namespace {

		constexpr const char *StateFileName = ".atomic-install.json";

		std::filesystem::path StatePath(const std::filesystem::path &root) {
			return root / StateFileName;
		}

		bool
		MoveTree(const std::filesystem::path &from, const std::filesystem::path &to, std::string &error) {
			std::error_code ignored;
			std::filesystem::rename(from, to, ignored);
			if (!ignored) return true;
			// Cross-device or a non-empty target: copy then remove.
			std::filesystem::copy(from, to, std::filesystem::copy_options::recursive, ignored);
			if (ignored) {
				error = "cannot move " + from.string() + " to " + to.string() + ": " + ignored.message();
				return false;
			}
			std::filesystem::remove_all(from, ignored);
			return true;
		}

		// Puts `from` at `to`, and what was there back when that fails.
		bool Replace(
			const std::filesystem::path &from,
			const std::filesystem::path &to,
			const std::filesystem::path &aside,
			std::string &error
		) {
			std::error_code failure;
			const bool had = std::filesystem::exists(to);
			if (had) {
				std::filesystem::rename(to, aside, failure);
				if (failure) {
					error = "cannot replace " + to.string() + ": " + failure.message() +
							". Close the program if it is running.";
					return false;
				}
			}
			if (MoveTree(from, to, error)) return true;
			std::filesystem::remove_all(to, failure);
			if (had) std::filesystem::rename(aside, to, failure);
			return false;
		}

		// Downloads, checks and unpacks one archive into `stage`.
		bool Unpack(
			const ManifestComponent &offer,
			const std::filesystem::path &archive,
			const std::filesystem::path &stage,
			const Downloader &downloader,
			const std::function<void(const std::string &)> &report,
			std::string &error
		) {
			// The archive and what comes out of it are on the disk together, and
			// the programs unpack to a little more than they pack to.
			std::error_code unknown;
			const auto room = std::filesystem::space(archive.parent_path(), unknown);
			if (!unknown && room.available < offer.Size * 5 / 2) {
				error = "not enough room in " + archive.parent_path().parent_path().string() + " for " +
						offer.Archive;
				return false;
			}
			report("Downloading " + offer.Archive);
			if (!downloader(offer.Url, archive, error)) return false;
			report("Checking " + offer.Archive);
			if (!VerifySha256(archive, offer.Sha256, error)) return false;
			report("Unpacking " + offer.Archive);
			if (!ExtractArchive(archive, stage, error)) return false;
			std::filesystem::remove(archive, unknown);
			return true;
		}

		// Installs one component and records it. `unpacked` names the archives this
		// run has unpacked already: one archive can hold several components.
		bool InstallOne(
			const Manifest &manifest,
			const std::string &id,
			const std::filesystem::path &root,
			const std::filesystem::path &scratch,
			const Downloader &downloader,
			const std::function<void(const std::string &)> &progress,
			std::set<std::string> &unpacked,
			InstallState &state,
			std::string &error
		) {
			const ManifestComponent *offer = FindOffer(manifest, id);
			if (offer == nullptr) {
				error = "release " + manifest.ReleaseTag + " has no '" + id + "' for " + manifest.Platform;
				return false;
			}
			const auto report = [&progress](const std::string &step) {
				if (progress) progress(step);
			};
			const std::filesystem::path stage = scratch / ("unpacked-" + offer->Archive);
			if (!unpacked.contains(offer->Archive)) {
				if (!Unpack(*offer, scratch / offer->Archive, stage, downloader, report, error)) return false;
				unpacked.insert(offer->Archive);
			}
			const std::filesystem::path folder = stage / (offer->Folder.empty() ? id : offer->Folder);
			if (!std::filesystem::is_directory(folder)) {
				error = offer->Archive + " holds no '" + id + "'";
				return false;
			}
			report("Installing " + id);
			if (!Replace(folder, root / id, scratch / ("replaced-" + id), error)) return false;
			state.Components[id] = {manifest.Version, manifest.Platform, offer->Archive, offer->Sha256};
			state.Version = manifest.Version;
			state.Platform = manifest.Platform;
			return SaveState(root, state, error);
		}

	} // namespace

	bool LoadState(const std::filesystem::path &root, InstallState &out, std::string &error) {
		out = InstallState{};
		const std::filesystem::path path = StatePath(root);
		if (!std::filesystem::exists(path)) return true;
		std::ifstream in(path);
		if (!in) {
			error = "cannot read install state " + path.string();
			return false;
		}
		nlohmann::json parsed;
		try {
			in >> parsed;
		} catch (const std::exception &exception) {
			error = std::string("install state is not JSON: ") + exception.what();
			return false;
		}
		if (!parsed.is_object()) {
			error = "install state is not an object";
			return false;
		}
		if (parsed.contains("version") && parsed["version"].is_string())
			out.Version = parsed["version"].get<std::string>();
		if (parsed.contains("platform") && parsed["platform"].is_string()) {
			out.Platform = parsed["platform"].get<std::string>();
		}
		if (parsed.contains("components") && parsed["components"].is_object()) {
			for (const auto &[id, record] : parsed["components"].items()) {
				if (!record.is_object()) continue;
				InstalledRecord entry;
				if (record.contains("version") && record["version"].is_string()) {
					entry.Version = record["version"].get<std::string>();
				}
				if (record.contains("platform") && record["platform"].is_string()) {
					entry.Platform = record["platform"].get<std::string>();
				}
				if (record.contains("archive") && record["archive"].is_string()) {
					entry.Archive = record["archive"].get<std::string>();
				}
				if (record.contains("sha256") && record["sha256"].is_string()) {
					entry.Sha256 = record["sha256"].get<std::string>();
				}
				out.Components[id] = entry;
			}
		}
		return true;
	}

	bool SaveState(const std::filesystem::path &root, const InstallState &state, std::string &error) {
		std::error_code ignored;
		std::filesystem::create_directories(root, ignored);
		nlohmann::json parsed;
		parsed["schema_version"] = 1;
		parsed["version"] = state.Version;
		parsed["platform"] = state.Platform;
		for (const auto &[id, record] : state.Components) {
			parsed["components"][id] = {
				{"version", record.Version},
				{"platform", record.Platform},
				{"archive", record.Archive},
				{"sha256", record.Sha256}
			};
		}
		const std::filesystem::path temporary = StatePath(root).string() + ".tmp";
		{
			std::ofstream out(temporary, std::ios::trunc);
			if (!out) {
				error = "cannot write install state " + temporary.string();
				return false;
			}
			out << parsed.dump(2) << "\n";
			if (!out) {
				error = "cannot write install state " + temporary.string();
				return false;
			}
		}
		std::filesystem::rename(temporary, StatePath(root), ignored);
		if (ignored) {
			error = "cannot replace install state: " + ignored.message();
			return false;
		}
		return true;
	}

	bool Install(
		const Manifest &manifest,
		const std::vector<std::string> &selected,
		const std::filesystem::path &root,
		const Downloader &downloader,
		const std::function<void(const std::string &)> &progress,
		std::string &error
	) {
		std::vector<Component> resolved;
		if (!Resolve(selected, resolved, error)) return false;
		InstallState state;
		if (!LoadState(root, state, error)) return false;
		std::error_code ignored;
		std::filesystem::create_directories(root, ignored);
		if (!std::filesystem::is_directory(root, ignored)) {
			error = "cannot create the install folder " + root.string();
			return false;
		}
		// Inside the root, so that putting a component in place is a rename.
		const std::filesystem::path scratch = root / ".installer-tmp";
		std::filesystem::remove_all(scratch, ignored);
		std::filesystem::create_directories(scratch, ignored);
		std::set<std::string> unpacked;
		bool ok = true;
		for (const Component &component : resolved) {
			ok = InstallOne(
				manifest, component.Id, root, scratch, downloader, progress, unpacked, state, error
			);
			if (!ok) break;
		}
		std::filesystem::remove_all(scratch, ignored);
		return ok;
	}

	const ManifestComponent *FindOffer(const Manifest &manifest, const std::string &id) {
		for (const ManifestComponent &component : manifest.Components) {
			if (component.Id == id) return &component;
		}
		return nullptr;
	}

	std::string
	DescribeComponent(const InstallState &state, const Manifest *manifest, const std::string &id) {
		const ManifestComponent *offer = manifest == nullptr ? nullptr : FindOffer(*manifest, id);
		const auto installed = state.Components.find(id);
		if (installed == state.Components.end()) {
			return manifest != nullptr && offer == nullptr ? "Not in this release" : "Not installed";
		}
		const std::string &version = installed->second.Version;
		if (offer == nullptr || offer->Sha256 == installed->second.Sha256) return "Installed " + version;
		// The same version with other contents is a release whose files were replaced.
		if (manifest->Version == version) return "Installed " + version + ", newer build available";
		return "Installed " + version + ", can change to " + manifest->Version;
	}

	bool Uninstall(
		const std::filesystem::path &root,
		const std::vector<std::string> &ids,
		size_t &removed,
		std::string &error
	) {
		removed = 0;
		InstallState state;
		if (!LoadState(root, state, error)) return false;
		std::error_code ignored;
		for (const std::string &id : ids) {
			// It names a folder to delete, so it has to be one of ours.
			if (Find(id) == nullptr) {
				error = "unknown component '" + id + "'";
				return false;
			}
		}
		for (const std::string &id : ids) {
			const std::filesystem::path dest = root / id;
			if (std::filesystem::exists(dest)) {
				std::filesystem::remove_all(dest, ignored);
				if (ignored) {
					error = "cannot remove " + dest.string() + ": " + ignored.message();
					return false;
				}
				++removed;
			}
			state.Components.erase(id);
		}
		return SaveState(root, state, error);
	}
}

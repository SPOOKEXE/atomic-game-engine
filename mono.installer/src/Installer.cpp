#include <installer/Installer.hpp>

#include <installer/Archives.hpp>
#include <installer/Catalogue.hpp>

#include <engine/net/fetch/Client.hpp>
#include <engine/net/tls/Trust.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <system_error>
#include <thread>

namespace installer {
	namespace {

		constexpr const char *StateFileName = ".atomic-install.json";

		std::filesystem::path StatePath(const std::filesystem::path &root) {
			return root / StateFileName;
		}

		bool ParseUrl(const std::string &url, std::string &host, uint16_t &port, bool &secure,
					  std::string &target) {
			const size_t schemeEnd = url.find("://");
			if (schemeEnd == std::string::npos) return false;
			const std::string scheme = url.substr(0, schemeEnd);
			if (scheme == "https") {
				secure = true;
				port = 443;
			} else if (scheme == "http") {
				secure = false;
				port = 80;
			} else {
				return false;
			}
			const std::string rest = url.substr(schemeEnd + 3);
			const size_t slash = rest.find('/');
			const std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
			target = slash == std::string::npos ? "/" : rest.substr(slash);
			const size_t colon = authority.rfind(':');
			if (colon != std::string::npos) {
				host = authority.substr(0, colon);
				try {
					port = static_cast<uint16_t>(std::stoul(authority.substr(colon + 1)));
				} catch (const std::exception &) {
					return false;
				}
			} else {
				host = authority;
			}
			return !host.empty() && !target.empty();
		}

		bool FetchToFile(const std::string &url, const std::filesystem::path &dest, std::string &error) {
			std::string host;
			std::string target;
			uint16_t port = 0;
			bool secure = false;
			if (!ParseUrl(url, host, port, secure, target)) {
				error = "unsupported download URL: " + url;
				return false;
			}
			engine::net::fetch::ClientSettings settings;
			settings.Answers.BodyBytes = 512ull * 1024 * 1024;
			settings.MaximumHeldBytes = 1024ull * 1024 * 1024;
			settings.MaximumInFlight = 1;
			settings.MaximumQueued = 1;
			settings.Trust = engine::net::tls::Trust::Make({}, &error);
			if (!settings.Trust) {
				error = "cannot load system certificate roots: " + error;
				return false;
			}
			auto client = engine::net::fetch::MakeClient(settings);
			engine::net::fetch::Request request;
			request.Host = host;
			request.Port = port;
			request.Secure = secure;
			request.Target = target;
			request.Headers.push_back({"User-Agent", "atomic-installer"});
			request.Headers.push_back({"Accept", "*/*"});
			std::string startError;
			const engine::net::fetch::RequestId id = client->Start(std::move(request), &startError);
			if (id == 0) {
				error = "cannot start download of " + url + ": " + startError;
				return false;
			}
			engine::net::fetch::Outcome outcome;
			while (!client->Take(outcome)) {
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
			if (!outcome.Error.empty()) {
				error = "download of " + url + " failed: " + outcome.Error;
				return false;
			}
			if (outcome.Got.Status < 200 || outcome.Got.Status >= 300) {
				error = "download of " + url + " answered HTTP " + std::to_string(outcome.Got.Status);
				return false;
			}
			std::error_code ignored;
			std::filesystem::create_directories(dest.parent_path(), ignored);
			std::ofstream out(dest, std::ios::binary | std::ios::trunc);
			if (!out) {
				error = "cannot write download to " + dest.string();
				return false;
			}
			out.write(reinterpret_cast<const char *>(outcome.Got.Body.data()),
					  static_cast<std::streamsize>(outcome.Got.Body.size()));
			return static_cast<bool>(out);
		}

		bool MoveTree(const std::filesystem::path &from, const std::filesystem::path &to, std::string &error) {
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
		if (parsed.contains("version") && parsed["version"].is_string()) out.Version = parsed["version"].get<std::string>();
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
			parsed["components"][id] = {{"version", record.Version},
										{"platform", record.Platform},
										{"archive", record.Archive},
										{"sha256", record.Sha256}};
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

	bool Install(const Manifest &manifest, const std::vector<std::string> &selected,
				 const std::filesystem::path &root, const Downloader &downloader,
				 const std::function<void(const std::string &)> &progress, std::string &error) {
		std::vector<Component> resolved;
		if (!Resolve(selected, resolved, error)) return false;
		InstallState state;
		if (!LoadState(root, state, error)) return false;
		std::error_code ignored;
		std::filesystem::create_directories(root, ignored);
		const std::filesystem::path temporaryRoot =
			root.parent_path() / (root.filename().string() + ".installer-tmp");
		std::filesystem::remove_all(temporaryRoot, ignored);
		std::filesystem::create_directories(temporaryRoot, ignored);
		bool ok = true;
		for (const Component &component : resolved) {
			const auto found = std::find_if(manifest.Components.begin(), manifest.Components.end(),
											[&](const ManifestComponent &entry) { return entry.Id == component.Id; });
			if (found == manifest.Components.end()) {
				error = "release " + manifest.ReleaseTag + " has no '" + component.Id + "' archive for " +
						manifest.Platform;
				ok = false;
				break;
			}
			if (progress) progress("Installing " + component.Id + " (" + found->Archive + ")");
			const std::filesystem::path archive = temporaryRoot / found->Archive;
			if (!downloader(found->Url, archive, error)) {
				ok = false;
				break;
			}
			if (!VerifySha256(archive, found->Sha256, error)) {
				ok = false;
				break;
			}
			const std::filesystem::path stage = temporaryRoot / ("stage-" + component.Id);
			if (!ExtractArchive(archive, stage, error)) {
				ok = false;
				break;
			}
			const std::filesystem::path top = stage / component.Id;
			const std::filesystem::path dest = root / component.Id;
			if (std::filesystem::exists(dest)) std::filesystem::remove_all(dest, ignored);
			if (std::filesystem::is_directory(top)) {
				if (!MoveTree(top, dest, error)) {
					ok = false;
					break;
				}
			} else {
				std::filesystem::create_directories(dest, ignored);
				for (const auto &entry : std::filesystem::directory_iterator(stage)) {
					if (!MoveTree(entry.path(), dest / entry.path().filename(), error)) {
						ok = false;
						break;
					}
				}
				if (!ok) break;
			}
			state.Components[component.Id] = {manifest.Version, manifest.Platform, found->Archive, found->Sha256};
			state.Version = manifest.Version;
			state.Platform = manifest.Platform;
			if (!SaveState(root, state, error)) {
				ok = false;
				break;
			}
		}
		std::filesystem::remove_all(temporaryRoot, ignored);
		return ok;
	}

	bool Uninstall(const std::filesystem::path &root, const std::vector<std::string> &ids, size_t &removed,
				   std::string &error) {
		removed = 0;
		InstallState state;
		if (!LoadState(root, state, error)) return false;
		std::error_code ignored;
		for (const std::string &id : ExpandBundles(ids)) {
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

	Downloader MakeFetchDownloader() {
		return [](const std::string &url, const std::filesystem::path &dest, std::string &error) {
			return FetchToFile(url, dest, error);
		};
	}
}

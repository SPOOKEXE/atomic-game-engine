#include <installer/Releases.hpp>

#include <installer/Catalogue.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>

namespace installer {
	namespace {

		bool IsHexDigest(std::string_view text) {
			if (text.size() != 64) return false;
			return std::all_of(text.begin(), text.end(), [](unsigned char c) {
				return std::isxdigit(c) != 0;
			});
		}

		std::string Lower(std::string_view text) {
			std::string out(text);
			std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
				return static_cast<char>(std::tolower(c));
			});
			return out;
		}

	} // namespace

	bool ParseRelease(std::string_view json, Release &out, std::string &error) {
		nlohmann::json parsed;
		try {
			parsed = nlohmann::json::parse(json);
		} catch (const std::exception &exception) {
			error = std::string("release is not JSON: ") + exception.what();
			return false;
		}
		if (parsed.is_array()) {
			if (parsed.empty()) {
				error = "the repository has no releases";
				return false;
			}
			parsed = nlohmann::json(parsed.front());
		}
		if (!parsed.is_object() || !parsed.contains("tag_name") || !parsed["tag_name"].is_string()) {
			error = "release answer has no tag_name";
			return false;
		}
		out = Release{};
		out.Tag = parsed["tag_name"].get<std::string>();
		out.Version = out.Tag.starts_with("v") ? out.Tag.substr(1) : out.Tag;
		if (!parsed.contains("assets") || !parsed["assets"].is_array()) {
			error = "release answer has no assets array";
			return false;
		}
		for (const auto &asset : parsed["assets"]) {
			if (!asset.is_object() || !asset.contains("name") || !asset["name"].is_string() ||
				!asset.contains("browser_download_url") || !asset["browser_download_url"].is_string()) {
				continue;
			}
			ReleaseAsset entry;
			entry.Name = asset["name"].get<std::string>();
			entry.Url = asset["browser_download_url"].get<std::string>();
			if (asset.contains("size") && asset["size"].is_number_unsigned()) {
				entry.Size = asset["size"].get<uint64_t>();
			}
			out.Assets.push_back(std::move(entry));
		}
		return true;
	}

	bool ParseManifest(std::string_view json, Manifest &out, std::string &error) {
		nlohmann::json parsed;
		try {
			parsed = nlohmann::json::parse(json);
		} catch (const std::exception &exception) {
			error = std::string("manifest is not JSON: ") + exception.what();
			return false;
		}
		if (!parsed.is_object() || !parsed.contains("version") || !parsed["version"].is_string() ||
			!parsed.contains("platform") || !parsed["platform"].is_string() ||
			!parsed.contains("components") || !parsed["components"].is_array()) {
			error = "manifest needs version, platform and a components array";
			return false;
		}
		out = Manifest{};
		out.Version = parsed["version"].get<std::string>();
		out.Platform = parsed["platform"].get<std::string>();
		if (parsed.contains("repo") && parsed["repo"].is_string()) out.Repo = parsed["repo"].get<std::string>();
		if (parsed.contains("release_tag") && parsed["release_tag"].is_string()) {
			out.ReleaseTag = parsed["release_tag"].get<std::string>();
		}
		for (const auto &entry : parsed["components"]) {
			if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string() ||
				!entry.contains("archive") || !entry["archive"].is_string() ||
				!entry.contains("url") || !entry["url"].is_string() ||
				!entry.contains("sha256") || !entry["sha256"].is_string()) {
				error = "manifest component needs id, archive, url and sha256";
				return false;
			}
			ManifestComponent component;
			component.Id = entry["id"].get<std::string>();
			component.Archive = entry["archive"].get<std::string>();
			component.Url = entry["url"].get<std::string>();
			component.Sha256 = Lower(entry["sha256"].get<std::string>());
			if (!IsHexDigest(component.Sha256)) {
				error = "manifest component '" + component.Id + "' has a non-SHA-256 digest";
				return false;
			}
			if (entry.contains("size") && entry["size"].is_number_unsigned()) {
				component.Size = entry["size"].get<uint64_t>();
			}
			if (entry.contains("requires") && entry["requires"].is_array()) {
				for (const auto &require : entry["requires"]) {
					if (require.is_string()) component.Requires.push_back(require.get<std::string>());
				}
			}
			out.Components.push_back(std::move(component));
		}
		if (out.Components.empty()) {
			error = "manifest has no components";
			return false;
		}
		return true;
	}

	std::string ParseSha256Sidecar(std::string_view text) {
		const size_t split = text.find_first_of(" \t\r\n");
		const std::string first(text.substr(0, split));
		return IsHexDigest(first) ? Lower(first) : std::string{};
	}

	bool ComponentsFromRelease(const Release &release, std::string_view platform,
							   const std::map<std::string, std::string> &digests, Manifest &out,
							   std::string &error) {
		out = Manifest{};
		out.Version = release.Version;
		out.Platform = std::string(platform);
		out.ReleaseTag = release.Tag;
		const std::string suffix = "-" + std::string(platform) + ".";
		for (const ReleaseAsset &asset : release.Assets) {
			if (!asset.Name.starts_with("atomic-") || asset.Name.find(suffix) == std::string::npos) continue;
			std::string base = asset.Name;
			if (base.ends_with(".tar.gz")) {
				base.resize(base.size() - 7);
			} else if (base.ends_with(".tgz") || base.ends_with(".zip")) {
				base.resize(base.size() - 4);
			} else {
				continue;
			}
			const std::string stem = base.substr(7); // "client-0.29.0-linux-x86_64"
			const size_t dash = stem.find('-');
			if (dash == std::string::npos) continue;
			const std::string id = stem.substr(0, dash);
			if (Find(id) == nullptr) continue;
			const auto digest = digests.find(asset.Name);
			if (digest == digests.end() || !IsHexDigest(digest->second)) continue;
			ManifestComponent component;
			component.Id = id;
			component.Archive = asset.Name;
			component.Url = asset.Url;
			component.Sha256 = Lower(digest->second);
			component.Size = asset.Size;
			out.Components.push_back(std::move(component));
		}
		if (out.Components.empty()) {
			error = "no verified " + std::string(platform) + " component archives in release '" + release.Tag + "'";
			return false;
		}
		return true;
	}

	std::string ManifestName(std::string_view platform) {
		return "manifest-" + std::string(platform) + ".json";
	}

	bool LoadManifest(const Release &release, std::string_view platform, const TextFetcher &fetch, Manifest &out,
					  std::string &error) {
		const std::string name = ManifestName(platform);
		for (const ReleaseAsset &asset : release.Assets) {
			if (asset.Name != name) continue;
			std::string text;
			if (!fetch(asset.Url, text, error) || !ParseManifest(text, out, error)) return false;
			if (out.Platform != platform) {
				error = name + " describes " + out.Platform;
				return false;
			}
			return true;
		}
		const std::string marker = "-" + std::string(platform) + ".";
		std::map<std::string, std::string> digests;
		for (const ReleaseAsset &asset : release.Assets) {
			if (!asset.Name.ends_with(".sha256") || asset.Name.find(marker) == std::string::npos) continue;
			std::string text;
			if (!fetch(asset.Url, text, error)) return false;
			const std::string digest = ParseSha256Sidecar(text);
			if (!digest.empty()) digests[asset.Name.substr(0, asset.Name.size() - 7)] = digest;
		}
		return ComponentsFromRelease(release, platform, digests, out, error);
	}

	bool ParseReleaseTags(std::string_view json, std::vector<std::string> &tags, std::string &error) {
		tags.clear();
		try {
			const nlohmann::json document = nlohmann::json::parse(json);
			if (!document.is_array()) {
				error = "releases answer is not a list";
				return false;
			}
			for (const auto &entry : document) {
				if (entry.is_object() && entry.contains("tag_name") && entry["tag_name"].is_string()) {
					tags.push_back(entry["tag_name"].get<std::string>());
				}
			}
		} catch (const std::exception &exception) {
			error = std::string("invalid releases JSON: ") + exception.what();
			return false;
		}
		if (tags.empty()) {
			error = "the repository has no releases to select from";
			return false;
		}
		return true;
	}

	std::string LatestReleaseUrl(std::string_view repo) {
		return "https://api.github.com/repos/" + std::string(repo) + "/releases?per_page=1";
	}

	std::string ReleaseUrl(std::string_view repo, std::string_view tag) {
		return "https://api.github.com/repos/" + std::string(repo) + "/releases/tags/" + std::string(tag);
	}

	std::string ReleasesUrl(std::string_view repo) {
		return "https://api.github.com/repos/" + std::string(repo) + "/releases?per_page=30";
	}

	std::string DownloadUrl(std::string_view repo, std::string_view tag, std::string_view asset) {
		return "https://github.com/" + std::string(repo) + "/releases/download/" + std::string(tag) + "/" +
			std::string(asset);
	}
}

#include <algorithm>
#include <cctype>
#include <installer/Catalogue.hpp>
#include <installer/Releases.hpp>
#include <nlohmann/json.hpp>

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

		bool ParseAsset(const nlohmann::json &asset, ReleaseAsset &out) {
			if (!asset.is_object() || !asset.contains("name") || !asset["name"].is_string() ||
				!asset.contains("browser_download_url") || !asset["browser_download_url"].is_string()) {
				return false;
			}
			out.Name = asset["name"].get<std::string>();
			out.Url = asset["browser_download_url"].get<std::string>();
			if (asset.contains("size") && asset["size"].is_number_unsigned())
				out.Size = asset["size"].get<uint64_t>();
			if (asset.contains("digest") && asset["digest"].is_string()) {
				const std::string digest = asset["digest"].get<std::string>();
				if (digest.starts_with("sha256:") && IsHexDigest(std::string_view(digest).substr(7))) {
					out.Sha256 = Lower(std::string_view(digest).substr(7));
				}
			}
			return true;
		}

		// The component whose own archive `name` is, or empty.
		std::string ComponentOf(const Release &release, const std::string &name, std::string_view platform) {
			for (const Component &component : Components()) {
				if (name == ArchiveName(component.Id, release.Version, platform)) return component.Id;
			}
			return {};
		}

		// The archive of every program in one, without its extension. It is also the
		// name of the folder in it.
		std::string WholeName(const Release &release, std::string_view platform) {
			return "atomic-" + release.Version + "-" + std::string(platform);
		}

		// The digest of an archive: a sidecar's when there is one, or GitHub's.
		std::string DigestOf(const ReleaseAsset &asset, const std::map<std::string, std::string> &digests) {
			const auto found = digests.find(asset.Name);
			if (found != digests.end() && IsHexDigest(found->second)) return Lower(found->second);
			return asset.Sha256;
		}

	} // namespace

	bool ParseReleases(std::string_view json, std::vector<Release> &out, std::string &error) {
		out.clear();
		nlohmann::json parsed;
		try {
			parsed = nlohmann::json::parse(json);
		} catch (const std::exception &exception) {
			error = std::string("the release list is not JSON: ") + exception.what();
			return false;
		}
		if (!parsed.is_array()) {
			error = "the release answer is not a list";
			return false;
		}
		for (const auto &listed : parsed) {
			if (!listed.is_object() || !listed.contains("tag_name") || !listed["tag_name"].is_string())
				continue;
			Release release;
			release.Tag = listed["tag_name"].get<std::string>();
			release.Version = release.Tag.starts_with("v") ? release.Tag.substr(1) : release.Tag;
			if (listed.contains("assets") && listed["assets"].is_array()) {
				for (const auto &asset : listed["assets"]) {
					ReleaseAsset entry;
					if (ParseAsset(asset, entry)) release.Assets.push_back(std::move(entry));
				}
			}
			out.push_back(std::move(release));
		}
		if (out.empty()) {
			error = "the repository has no releases";
			return false;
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
		if (parsed.contains("repo") && parsed["repo"].is_string())
			out.Repo = parsed["repo"].get<std::string>();
		if (parsed.contains("release_tag") && parsed["release_tag"].is_string()) {
			out.ReleaseTag = parsed["release_tag"].get<std::string>();
		}
		for (const auto &entry : parsed["components"]) {
			if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string() ||
				!entry.contains("archive") || !entry["archive"].is_string() || !entry.contains("url") ||
				!entry["url"].is_string() || !entry.contains("sha256") || !entry["sha256"].is_string()) {
				error = "manifest component needs id, archive, url and sha256";
				return false;
			}
			ManifestComponent component;
			component.Id = entry["id"].get<std::string>();
			component.Archive = entry["archive"].get<std::string>();
			component.Url = entry["url"].get<std::string>();
			component.Sha256 = Lower(entry["sha256"].get<std::string>());
			// It names a file on this machine too, so it may not lead anywhere else.
			if (component.Archive.empty() || component.Archive.find_first_of("/\\:") != std::string::npos) {
				error =
					"manifest component '" + component.Id + "' has an archive name that is not a file name";
				return false;
			}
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

	bool ComponentsFromRelease(
		const Release &release,
		std::string_view platform,
		const std::map<std::string, std::string> &digests,
		Manifest &out,
		std::string &error
	) {
		out = Manifest{};
		out.Version = release.Version;
		out.Platform = std::string(platform);
		out.ReleaseTag = release.Tag;
		const auto offer = [&out](const std::string &id, const ReleaseAsset &asset, std::string digest) {
			ManifestComponent component;
			component.Id = id;
			component.Archive = asset.Name;
			component.Url = asset.Url;
			component.Sha256 = std::move(digest);
			component.Size = asset.Size;
			out.Components.push_back(std::move(component));
		};
		for (const ReleaseAsset &asset : release.Assets) {
			const std::string id = ComponentOf(release, asset.Name, platform);
			const std::string digest = DigestOf(asset, digests);
			if (!id.empty() && !digest.empty()) offer(id, asset, digest);
		}
		if (out.Components.empty()) {
			const std::string whole = WholeName(release, platform);
			for (const ReleaseAsset &asset : release.Assets) {
				const std::string digest = DigestOf(asset, digests);
				if (asset.Name != whole + "." + ArchiveExtension(platform) || digest.empty()) continue;
				for (const Component &component : Components()) {
					// A bundle of two programs that the archive holds apart.
					if (component.Id == "runtime") continue;
					offer(component.Id, asset, digest);
					out.Components.back().Folder = whole + "/" + component.Id;
				}
			}
		}
		if (out.Components.empty()) {
			error = "no verified " + std::string(platform) + " component archives in release '" +
					release.Tag + "'";
			return false;
		}
		return true;
	}

	std::string ManifestName(std::string_view platform) {
		return "manifest-" + std::string(platform) + ".json";
	}

	bool LoadManifest(
		const Release &release,
		std::string_view platform,
		const TextFetcher &fetch,
		Manifest &out,
		std::string &error
	) {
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
		// Only the sidecars of archives GitHub gives no digest for.
		std::map<std::string, std::string> digests;
		for (const ReleaseAsset &asset : release.Assets) {
			if (!asset.Name.ends_with(".sha256")) continue;
			const std::string archive = asset.Name.substr(0, asset.Name.size() - 7);
			const auto described =
				std::find_if(release.Assets.begin(), release.Assets.end(), [&](const ReleaseAsset &other) {
					return other.Name == archive;
				});
			if (described == release.Assets.end() || !described->Sha256.empty() ||
				ComponentOf(release, archive, platform).empty()) {
				continue;
			}
			std::string text;
			if (!fetch(asset.Url, text, error)) return false;
			const std::string digest = ParseSha256Sidecar(text);
			if (!digest.empty()) digests[archive] = digest;
		}
		return ComponentsFromRelease(release, platform, digests, out, error);
	}

	bool OffersPlatform(const Release &release, std::string_view platform) {
		const std::string whole = WholeName(release, platform) + "." + ArchiveExtension(platform);
		return std::any_of(release.Assets.begin(), release.Assets.end(), [&](const ReleaseAsset &asset) {
			return asset.Name == ManifestName(platform) || asset.Name == whole ||
				   !ComponentOf(release, asset.Name, platform).empty();
		});
	}

	bool FetchReleases(
		const std::string &repo,
		std::string_view platform,
		const TextFetcher &fetch,
		std::vector<Release> &out,
		std::string &error
	) {
		std::string body;
		if (!fetch(ReleasesUrl(repo), body, error) || !ParseReleases(body, out, error)) return false;
		std::erase_if(out, [platform](const Release &release) { return !OffersPlatform(release, platform); });
		if (out.empty()) error = repo + " has no release for " + std::string(platform);
		return !out.empty();
	}

	const Release *FindRelease(const std::vector<Release> &releases, std::string_view tag) {
		for (const Release &release : releases) {
			if (release.Tag == tag) return &release;
		}
		return nullptr;
	}

	std::string ReleasesUrl(std::string_view repo) {
		return "https://api.github.com/repos/" + std::string(repo) + "/releases?per_page=100";
	}
}

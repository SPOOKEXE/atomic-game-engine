#include <installer/Catalogue.hpp>

#include <algorithm>
#include <map>

namespace installer {
	namespace {

#if defined(_WIN32)
		constexpr std::string_view HostPlatform = "windows-x86_64";
#elif defined(__APPLE__)
#	if defined(__aarch64__) || defined(__arm64__)
		constexpr std::string_view HostPlatform = "macos-arm64";
#	else
		constexpr std::string_view HostPlatform = "macos-x86_64";
#	endif
#elif defined(__linux__)
#	if defined(__x86_64__)
		constexpr std::string_view HostPlatform = "linux-x86_64";
#	elif defined(__aarch64__)
		constexpr std::string_view HostPlatform = "linux-arm64";
#	else
		constexpr std::string_view HostPlatform = "linux-x86_64";
#	endif
#else
		constexpr std::string_view HostPlatform = "linux-x86_64";
#endif

		const std::map<std::string, std::vector<std::string>> Bundles = {
			{"runtime", {"client", "launcher"}},
		};

	} // namespace

	std::vector<Component> Components() {
		return {
			{"client", "Client", "Play games and connect to servers over LAN or online.", {}},
			{"server", "Server", "Host games for other clients on a LAN or over the internet.", {}},
			{"cdn", "CDN", "Serve game content assets remotely. Minimal install: no game, no renderer.", {}},
			{"studio", "Studio", "The editor for building games and worlds.", {}},
			{"launcher", "Launcher", "The front door: pick a mode and run a staged program.", {}},
		};
	}

	const Component *Find(std::string_view id) {
		for (const Component &component : Components()) {
			if (component.Id == id) return &component;
		}
		return nullptr;
	}

	std::string DetectPlatform() {
		return std::string(HostPlatform);
	}

	std::string ArchiveExtension(std::string_view platform) {
		return platform.starts_with("windows") ? "zip" : "tar.gz";
	}

	std::string ArchiveName(std::string_view id, std::string_view version, std::string_view platform) {
		return "atomic-" + std::string(id) + "-" + std::string(version) + "-" + std::string(platform) + "." +
			ArchiveExtension(platform);
	}

	std::vector<std::string> ExpandBundles(const std::vector<std::string> &selected) {
		std::vector<std::string> expanded;
		for (const std::string &item : selected) {
			const auto bundle = Bundles.find(item);
			if (bundle == Bundles.end()) {
				expanded.push_back(item);
			} else {
				for (const std::string &part : bundle->second) {
					if (std::find(expanded.begin(), expanded.end(), part) == expanded.end()) expanded.push_back(part);
				}
			}
		}
		return expanded;
	}

	bool Resolve(const std::vector<std::string> &selected, std::vector<Component> &resolved, std::string &error) {
		resolved.clear();
		std::vector<std::string> visiting;
		std::vector<std::string> done;
		const auto visit = [&](const std::string &id, auto &&self) -> bool {
			if (std::find(done.begin(), done.end(), id) != done.end()) return true;
			if (std::find(visiting.begin(), visiting.end(), id) != visiting.end()) {
				error = "dependency cycle involving '" + id + "'";
				return false;
			}
			const Component *component = Find(id);
			if (component == nullptr) {
				error = "unknown component '" + id + "'";
				return false;
			}
			visiting.push_back(id);
			for (const std::string &require : component->Requires) {
				if (!self(require, self)) return false;
			}
			visiting.pop_back();
			done.push_back(id);
			resolved.push_back(*component);
			return true;
		};
		for (const std::string &id : ExpandBundles(selected)) {
			if (!visit(id, visit)) return false;
		}
		return true;
	}
}

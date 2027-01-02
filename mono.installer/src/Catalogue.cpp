#include <engine/core/Paths.hpp>

#include <algorithm>
#include <installer/Catalogue.hpp>

namespace installer {
	namespace {

#if defined(_WIN32)
		constexpr std::string_view HostPlatform = "windows-x86_64";
#elif defined(__APPLE__)
#if defined(__aarch64__) || defined(__arm64__)
		constexpr std::string_view HostPlatform = "macos-arm64";
#else
		constexpr std::string_view HostPlatform = "macos-x86_64";
#endif
#elif defined(__linux__)
#if defined(__x86_64__)
		constexpr std::string_view HostPlatform = "linux-x86_64";
#elif defined(__aarch64__)
		constexpr std::string_view HostPlatform = "linux-arm64";
#else
		constexpr std::string_view HostPlatform = "linux-x86_64";
#endif
#else
		constexpr std::string_view HostPlatform = "linux-x86_64";
#endif

	} // namespace

	const std::vector<Component> &Components() {
		static const std::vector<Component> components = {
			{"runtime",
			 "Runtime",
			 "Play any exported game: the client and the launcher in one download.",
			 {}},
			{"client", "Client", "Play games and connect to servers over LAN or online.", {}},
			{"server", "Server", "Host games for other clients on a LAN or over the internet.", {}},
			{"cdn", "CDN", "Serve game content assets remotely. Minimal install: no game, no renderer.", {}},
			{"studio", "Studio", "The editor for building games and worlds.", {}},
			{"launcher", "Launcher", "The front door: pick a mode and run a staged program.", {}},
		};
		return components;
	}

	const Component *Find(std::string_view id) {
		for (const Component &component : Components()) {
			if (component.Id == id) return &component;
		}
		return nullptr;
	}

	std::filesystem::path ExecutableOf(const std::filesystem::path &root, std::string_view id) {
		const std::filesystem::path directory = root / id;
		if (id == "runtime") return directory / "launcher" / engine::core::Paths::Program("launcher");
		return directory / engine::core::Paths::Program(id);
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

	bool
	Resolve(const std::vector<std::string> &selected, std::vector<Component> &resolved, std::string &error) {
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
		for (const std::string &id : selected) {
			if (!visit(id, visit)) return false;
		}
		return true;
	}
}

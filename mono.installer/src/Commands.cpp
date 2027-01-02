#include <cstdio>
#include <installer/Catalogue.hpp>
#include <installer/Commands.hpp>
#include <installer/Installer.hpp>
#include <installer/Releases.hpp>
#include <installer/Shortcuts.hpp>
#include <sstream>

namespace installer {
	namespace {

		int Refuse(const std::string &error) {
			std::fprintf(stderr, "%s\n", error.c_str());
			return 1;
		}

		// Prints a line whenever another tenth of the file has arrived.
		Transfer PrintedTransfer() {
			Transfer transfer;
			transfer.Progress = [tenth = uint64_t{0}](uint64_t done, uint64_t total) mutable {
				const uint64_t now = total == 0 ? 0 : done * 10 / total;
				if (now != tenth && now > 0) {
					std::printf(
						"  %3llu%% of %llu MB\n",
						static_cast<unsigned long long>(now * 10),
						static_cast<unsigned long long>(total / 1000000)
					);
					std::fflush(stdout);
				}
				tenth = now;
			};
			return transfer;
		}

	} // namespace

	std::vector<std::string> SplitNames(const std::string &names) {
		std::vector<std::string> parts;
		std::istringstream in(names);
		std::string part;
		while (std::getline(in, part, ',')) {
			if (!part.empty()) parts.push_back(part);
		}
		return parts;
	}

	int RunCommands(const CommandRequest &request, const Asker &ask) {
		std::string error;
		if (!request.Remove.empty()) {
			size_t removed = 0;
			if (!Uninstall(request.Root, request.Remove, removed, error)) return Refuse(error);
			for (const std::string &id : request.Remove)
				RemoveDesktopShortcut(id, DefaultApplicationsDir());
			std::printf("Removed %zu component(s) from %s\n", removed, request.Root.string().c_str());
		}
		if (request.Install.empty() && !request.List) return 0;

		const TextFetcher fetch = MakeTextFetcher(ask);
		std::vector<Release> releases;
		Manifest manifest;
		if (!FetchReleases(request.Repo, request.Platform, fetch, releases, error)) return Refuse(error);
		const Release *chosen =
			request.Release.empty() ? &releases.front() : FindRelease(releases, request.Release);
		if (chosen == nullptr) {
			return Refuse("there is no release " + request.Release + " for " + request.Platform);
		}
		if (!LoadManifest(*chosen, request.Platform, fetch, manifest, error)) return Refuse(error);

		if (!request.Install.empty()) {
			const auto print = [](const std::string &step) {
				std::printf("%s\n", step.c_str());
				std::fflush(stdout);
			};
			if (!Install(
					manifest,
					request.Install,
					request.Root,
					MakeFileFetcher(ask, PrintedTransfer()),
					print,
					error
				)) {
				return Refuse(error);
			}
			for (const std::string &id : request.Install) {
				std::string problem;
				if (request.Shortcuts &&
					!InstallDesktopShortcut(
						id, Find(id)->Label, ExecutableOf(request.Root, id), DefaultApplicationsDir(), problem
					)) {
					std::printf("No shortcut: %s\n", problem.c_str());
				}
			}
			std::printf("Installed %s in %s\n", manifest.Version.c_str(), request.Root.string().c_str());
		}
		if (request.List) {
			InstallState state;
			if (!LoadState(request.Root, state, error)) return Refuse(error);
			std::printf("Releases for %s:", request.Platform.c_str());
			for (const Release &release : releases)
				std::printf(" %s", release.Tag.c_str());
			std::printf("\n%s in %s:\n", chosen->Tag.c_str(), request.Root.string().c_str());
			for (const Component &component : Components()) {
				std::printf(
					"  %-9s %s\n",
					component.Id.c_str(),
					DescribeComponent(state, &manifest, component.Id).c_str()
				);
			}
		}
		return 0;
	}
}

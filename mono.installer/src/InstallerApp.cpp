#include <installer/InstallerApp.hpp>

#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/net/fetch/Client.hpp>
#include <engine/net/tls/Trust.hpp>

#include <imgui.h>

#include <installer/BuildFromSource.hpp>
#include <installer/Catalogue.hpp>
#include <installer/Installer.hpp>
#include <installer/Shortcuts.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

namespace installer {
	namespace {

		// Fetch a small answer (release JSON, a manifest, a digest) as text.
		bool FetchText(const std::string &url, std::string &body, std::string &error) {
			const size_t schemeEnd = url.find("://");
			if (schemeEnd == std::string::npos) {
				error = "unsupported URL: " + url;
				return false;
			}
			const bool secure = url.substr(0, schemeEnd) == "https";
			const std::string rest = url.substr(schemeEnd + 3);
			const size_t slash = rest.find('/');
			const std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
			std::string host = authority;
			uint16_t port = secure ? 443 : 80;
			if (const size_t colon = authority.rfind(':'); colon != std::string::npos) {
				host = authority.substr(0, colon);
				try {
					port = static_cast<uint16_t>(std::stoul(authority.substr(colon + 1)));
				} catch (const std::exception &) {
					error = "bad port in " + url;
					return false;
				}
			}
			engine::net::fetch::ClientSettings settings;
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
			request.Target = slash == std::string::npos ? "/" : rest.substr(slash);
			request.Headers.push_back({"Accept", "application/vnd.github+json"});
			request.Headers.push_back({"User-Agent", "atomic-installer"});
			std::string startError;
			const engine::net::fetch::RequestId id = client->Start(std::move(request), &startError);
			if (id == 0) {
				error = "cannot start fetch of " + url + ": " + startError;
				return false;
			}
			engine::net::fetch::Outcome outcome;
			while (!client->Take(outcome)) std::this_thread::sleep_for(std::chrono::milliseconds(10));
			if (!outcome.Error.empty()) {
				error = "fetch of " + url + " failed: " + outcome.Error;
				return false;
			}
			if (outcome.Got.Status < 200 || outcome.Got.Status >= 300) {
				error = "fetch of " + url + " answered HTTP " + std::to_string(outcome.Got.Status);
				return false;
			}
			body.assign(reinterpret_cast<const char *>(outcome.Got.Body.data()), outcome.Got.Body.size());
			return true;
		}

		InstallState StateOf(const std::filesystem::path &root) {
			InstallState state;
			std::string error;
			if (!LoadState(root, state, error)) {
				ENGINE_WARN("installer: {}", error);
				return InstallState{};
			}
			return state;
		}

	} // namespace

	InstallerApp::InstallerApp() = default;

	InstallerApp::~InstallerApp() {
		if (Worker.joinable()) Worker.join();
	}

	bool InstallerApp::Initialise(const Options &options, std::string &error) {
		Settings = options;
		if (Settings.Platform.empty()) Settings.Platform = DetectPlatform();
		if (Settings.Root.empty()) {
			Settings.Root = engine::core::Paths::Base().parent_path() / "atomic";
		}
		SourceDirText = (Settings.Root.parent_path() / "atomic-source").string();
		OutputDirText = (Settings.Root.parent_path() / "atomic-source-output").string();
		SourceTargets.assign(Components().size(), true);
		if (!View.Open("Atomic installer", Settings.Width, Settings.Height, Settings.Scale, Settings.Headless,
					   error)) {
			return false;
		}
		Installed = StateOf(Settings.Root);
		return true;
	}

	int InstallerApp::Run() {
		engine::core::FrameClock clock;
		bool open = true;
		while (open) {
			open = View.Begin(clock.Tick());
			{
				std::lock_guard<std::mutex> lock(JobMutex);
				Draw();
			}
			View.End();
			++FramesDrawn;
			if (Settings.MaximumFrames >= 0 && FramesDrawn >= Settings.MaximumFrames) break;
			if (Settings.Headless) std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		if (!OpenOnExit.empty() && !LaunchDetached(ExecutableOf(Settings.Root, OpenOnExit))) {
			ENGINE_WARN("installer: could not open '{}' on exit", OpenOnExit);
		}
		return 0;
	}

	void InstallerApp::RunJob(const std::string &status, std::function<Changes(std::string &error)> job) {
		if (Worker.joinable()) Worker.join();
		Working = true;
		JobStatus = status;
		JobError.clear();
		Worker = std::thread([this, job = std::move(job)] {
			std::string error;
			Changes changes;
			// An exception that leaves a thread ends the program, and the
			// filesystem calls below a job throw.
			try {
				changes = job(error);
			} catch (const std::exception &exception) {
				error = exception.what();
			}
			if (!error.empty()) ENGINE_WARN("installer: {}", error);
			std::lock_guard<std::mutex> lock(JobMutex);
			if (changes) changes();
			JobError = error;
			Working = false;
		});
	}

	void InstallerApp::Report(const std::string &status) {
		std::lock_guard<std::mutex> lock(JobMutex);
		JobStatus = status;
	}

	void InstallerApp::Offer(const Manifest &manifest) {
		Current = manifest;
		HasManifest = true;
		Checked.assign(Current.Components.size(), false);
		for (size_t index = 0; index < Current.Components.size(); ++index) {
			Checked[index] = Installed.Components.count(Current.Components[index].Id) != 0;
		}
	}

	std::vector<std::string> InstallerApp::Selection() {
		std::vector<std::string> selected;
		for (size_t index = 0; index < Current.Components.size(); ++index) {
			if (index < Checked.size() && Checked[index]) selected.push_back(Current.Components[index].Id);
		}
		if (selected.empty()) Status = "Select at least one component first.";
		return selected;
	}

	void InstallerApp::Draw() {
		// The panel fills the window: the installer is one screen, not a
		// floating card over an empty desktop.
		const ImVec2 display = ImGui::GetIO().DisplaySize;
		ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
		ImGui::SetNextWindowSize(display);
		ImGui::Begin("Atomic installer", nullptr,
					 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
		if (ImGui::BeginTabBar("Installer tabs")) {
			if (ImGui::BeginTabItem("Install")) {
				DrawInstall();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Build from Source")) {
				DrawBuildFromSource();
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
		ImGui::End();
	}

	void InstallerApp::DrawInstall() {
		ImGui::Text("Install only what you need. Change the selection any time.");
		ImGui::Separator();
		char repoBuffer[128];
		std::strncpy(repoBuffer, Settings.Repo.c_str(), sizeof(repoBuffer) - 1);
		repoBuffer[sizeof(repoBuffer) - 1] = '\0';
		if (ImGui::InputText("GitHub repository", repoBuffer, sizeof(repoBuffer))) {
			Settings.Repo = repoBuffer;
			HasManifest = false;
			VersionTags.clear();
			SelectedTag.clear();
		}
		ImGui::Text("Install root: %s", Settings.Root.string().c_str());
		ImGui::Text("Platform: %s", Settings.Platform.c_str());
		ImGui::Checkbox("Create desktop shortcuts", &DesktopShortcuts);
		{
			std::vector<const char *> choices = {"Nothing"};
			for (const Component &component : Components()) choices.push_back(component.Id.c_str());
			int current = 0;
			for (size_t index = 1; index < choices.size(); ++index) {
				if (OpenOnExit == choices[index]) current = static_cast<int>(index);
			}
			if (ImGui::Combo("Open on exit", &current, choices.data(), static_cast<int>(choices.size()))) {
				OpenOnExit = current == 0 ? "" : choices[static_cast<size_t>(current)];
			}
		}
		ImGui::Separator();

		const bool busy = Working;
		{
			std::vector<const char *> versions;
			versions.push_back("Latest");
			for (const std::string &tag : VersionTags) versions.push_back(tag.c_str());
			int current = 0;
			for (size_t index = 0; index < VersionTags.size(); ++index) {
				if (SelectedTag == VersionTags[index]) current = static_cast<int>(index) + 1;
			}
			if (ImGui::Combo("Release version", &current, versions.data(), static_cast<int>(versions.size())) &&
				!busy) {
				StartFetch(current == 0 ? std::string() : VersionTags[static_cast<size_t>(current) - 1]);
			}
			ImGui::SameLine();
			if (ImGui::Button("Refresh versions") && !busy) StartFetchVersions();
		}
		if (ImGui::Button("Check for releases") && !busy) StartFetch();
		ImGui::SameLine();
		if (ImGui::Button("Install / Update selected") && !busy && HasManifest) StartInstall();
		ImGui::SameLine();
		if (ImGui::Button("Remove selected") && !busy) StartUninstall();

		if (HasManifest) {
			if (LocalManifest) {
				ImGui::Text("Built from source: %s", Current.Version.c_str());
			} else {
				ImGui::Text("Release %s (%s)", Current.ReleaseTag.c_str(), Current.Version.c_str());
			}
			for (size_t index = 0; index < Current.Components.size(); ++index) {
				const ManifestComponent &component = Current.Components[index];
				bool checked = index < Checked.size() ? Checked[index] : Installed.Components.count(component.Id) != 0;
				if (ImGui::Checkbox(component.Id.c_str(), &checked)) {
					if (index >= Checked.size()) Checked.resize(index + 1, false);
					Checked[index] = checked;
				}
				ImGui::SameLine();
				const char *state = Installed.Components.count(component.Id) ? "installed" : "not installed";
				ImGui::Text("%s - %s", component.Archive.c_str(), state);
			}
		} else {
			ImGui::Text("No release loaded yet.");
		}

		DrawJob();
	}

	void InstallerApp::DrawJob() {
		if (Working) ImGui::TextWrapped("Working: %s", JobStatus.c_str());
		if (!JobError.empty()) {
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
			ImGui::TextWrapped("%s", JobError.c_str());
			ImGui::PopStyleColor();
		}
		ImGui::TextWrapped("%s", Status.c_str());
	}

	void InstallerApp::DrawBuildFromSource() {
		ImGui::TextWrapped(
			"Clone the repository, build the release preset, and package component archives on this machine. "
			"The built archives then install from the Install tab, exactly like a downloaded release."
		);
		ImGui::Separator();
		const bool busy = Working;

		{
			std::vector<const char *> branches;
			for (const std::string &branch : SourceBranches) branches.push_back(branch.c_str());
			int current = -1;
			for (size_t index = 0; index < SourceBranches.size(); ++index) {
				if (SourceBranch == SourceBranches[index]) current = static_cast<int>(index);
			}
			if (!branches.empty() && ImGui::Combo("Branch", &current, branches.data(),
												  static_cast<int>(branches.size()))) {
				SourceBranch = SourceBranches[static_cast<size_t>(current)];
			}
			if (!branches.empty()) ImGui::SameLine();
			if (ImGui::Button("Refresh branches") && !busy) StartRefreshBranches();
		}
		char commitBuffer[64];
		std::strncpy(commitBuffer, SourceCommit.c_str(), sizeof(commitBuffer) - 1);
		commitBuffer[sizeof(commitBuffer) - 1] = '\0';
		if (ImGui::InputText("Commit hash (blank = latest)", commitBuffer, sizeof(commitBuffer))) {
			SourceCommit = commitBuffer;
		}
		char sourceBuffer[512];
		std::strncpy(sourceBuffer, SourceDirText.c_str(), sizeof(sourceBuffer) - 1);
		sourceBuffer[sizeof(sourceBuffer) - 1] = '\0';
		if (ImGui::InputText("Source directory", sourceBuffer, sizeof(sourceBuffer))) {
			SourceDirText = sourceBuffer;
		}
		char outputBuffer[512];
		std::strncpy(outputBuffer, OutputDirText.c_str(), sizeof(outputBuffer) - 1);
		outputBuffer[sizeof(outputBuffer) - 1] = '\0';
		if (ImGui::InputText("Output directory", outputBuffer, sizeof(outputBuffer))) {
			OutputDirText = outputBuffer;
		}
		ImGui::Separator();
		ImGui::Text("Build:");
		const std::vector<Component> &catalogue = Components();
		for (size_t index = 0; index < catalogue.size(); ++index) {
			bool on = SourceTargets[index];
			if (ImGui::Checkbox(catalogue[index].Id.c_str(), &on)) SourceTargets[index] = on;
		}
		if (ImGui::Button("Build from source") && !busy) StartBuild();
		DrawJob();
	}

	void InstallerApp::StartFetch(const std::string &tag) {
		RunJob(tag.empty() ? "Fetching latest release..." : "Fetching release " + tag + "...",
			   [this, tag, repo = Settings.Repo, platform = Settings.Platform](std::string &error) -> Changes {
				   std::string body;
				   Release release;
				   Manifest manifest;
				   if (!FetchText(tag.empty() ? LatestReleaseUrl(repo) : ReleaseUrl(repo, tag), body, error) ||
					   !ParseRelease(body, release, error) ||
					   !LoadManifest(release, platform, FetchText, manifest, error)) {
					   return {};
				   }
				   return [this, tag, manifest] {
					   Offer(manifest);
					   LocalManifest = false;
					   SelectedTag = tag;
					   Status = "Select components and install. The selection can change any time.";
				   };
			   });
	}

	void InstallerApp::StartFetchVersions() {
		RunJob("Fetching release versions...", [this, repo = Settings.Repo](std::string &error) -> Changes {
			std::string body;
			std::vector<std::string> tags;
			if (!FetchText(ReleasesUrl(repo), body, error) || !ParseReleaseTags(body, tags, error)) return {};
			return [this, tags] { VersionTags = tags; };
		});
	}

	void InstallerApp::StartInstall() {
		const std::vector<std::string> selected = Selection();
		if (selected.empty()) return;
		// A locally built manifest's URLs are bare archive names in the build
		// output; everything else downloads from the release.
		const Downloader downloader = LocalManifest ? MakeLocalDownloader(LocalDirectory) : MakeFetchDownloader();
		RunJob("Installing...",
			   [this, selected, downloader, manifest = Current, root = Settings.Root,
				shortcuts = DesktopShortcuts](std::string &error) -> Changes {
				   const bool ok = Install(manifest, selected, root, downloader,
										   [this](const std::string &step) { Report(step); }, error);
				   std::string status = "Installed: " + manifest.ReleaseTag;
				   if (ok && shortcuts) {
					   for (const std::string &id : selected) {
						   const Component *component = Find(id);
						   std::string problem;
						   if (!InstallDesktopShortcut(id, component != nullptr ? component->Label : id,
													   ExecutableOf(root, id), DefaultApplicationsDir(), problem)) {
							   status += "\nNo shortcut: " + problem;
						   }
					   }
				   }
				   // Components that landed before a failure are recorded, so the
				   // list is read again either way.
				   return [this, ok, status, state = StateOf(root)] {
					   Installed = state;
					   if (ok) Status = status;
				   };
			   });
	}

	void InstallerApp::StartUninstall() {
		const std::vector<std::string> selected = Selection();
		if (selected.empty()) return;
		RunJob("Removing...", [this, selected, root = Settings.Root](std::string &error) -> Changes {
			size_t removed = 0;
			const bool ok = Uninstall(root, selected, removed, error);
			return [this, ok, removed, state = StateOf(root)] {
				Installed = state;
				if (ok) Status = "Removed: " + std::to_string(removed) + " component(s).";
			};
		});
	}

	void InstallerApp::StartRefreshBranches() {
		RunJob("Fetching branches...", [this, repo = Settings.Repo](std::string &error) -> Changes {
			std::vector<std::string> branches;
			if (!ListBranches(repo, FetchText, branches, error)) {
				if (error.empty()) error = repo + " has no branches";
				return {};
			}
			return [this, branches] {
				const auto has = [&branches](const std::string &name) {
					return std::find(branches.begin(), branches.end(), name) != branches.end();
				};
				SourceBranches = branches;
				if (!has(SourceBranch)) SourceBranch = has("main") ? "main" : branches.front();
			};
		});
	}

	void InstallerApp::StartBuild() {
		BuildRequest request;
		request.Repo = Settings.Repo;
		request.Branch = SourceBranch;
		request.Commit = SourceCommit;
		request.SourceDir = SourceDirText;
		request.OutputDir = OutputDirText;
		request.Platform = Settings.Platform;
		const std::vector<Component> &catalogue = Components();
		for (size_t index = 0; index < catalogue.size(); ++index) {
			if (SourceTargets[index]) request.Targets.push_back(catalogue[index].Id);
		}
		if (request.Targets.empty()) {
			Status = "Select at least one component to build.";
			return;
		}
		// A blank commit is the tip of the branch, which is what a clone checks
		// out, and a blank branch is the repository's own default.
		RunJob("Building from source. The console shows the build's output.",
			   [this, request](std::string &error) -> Changes {
				   std::string version;
				   Manifest manifest;
				   if (!BuildFromSource(request, MakeProcessRunner(), error) ||
					   !ReadVersion(request.SourceDir, version, error) ||
					   !ManifestFromLocalArchives(request.OutputDir, version, request.Platform, manifest, error)) {
					   return {};
				   }
				   return [this, manifest, version, directory = request.OutputDir] {
					   Offer(manifest);
					   LocalManifest = true;
					   LocalDirectory = directory;
					   Status =
						   "Built " + version + " from source. Select components on the Install tab to install them.";
				   };
			   });
	}
}

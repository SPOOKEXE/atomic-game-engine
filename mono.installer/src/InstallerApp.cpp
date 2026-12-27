#include <installer/InstallerApp.hpp>

#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/net/fetch/Client.hpp>
#include <engine/net/tls/Trust.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/parallel/Settings.hpp>
#include <engine/ui/Theme.hpp>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <installer/BuildFromSource.hpp>
#include <installer/Catalogue.hpp>
#include <installer/Installer.hpp>
#include <installer/Shortcuts.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>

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

	} // namespace

	InstallerApp::InstallerApp() = default;

	InstallerApp::~InstallerApp() {
		if (Worker.joinable()) Worker.join();
		Interface.Shutdown();
		Renderer.Shutdown();
		if (Window != nullptr) {
			SDL_DestroyWindow(Window);
			Window = nullptr;
		}
		SDL_Quit();
	}

	bool InstallerApp::Initialise(const Options &options) {
		Settings = options;
		if (Settings.Platform.empty()) Settings.Platform = DetectPlatform();
		if (Settings.Root.empty()) {
			Settings.Root = engine::core::Paths::Base().parent_path() / "atomic";
		}
		SourceDirText = (Settings.Root.parent_path() / "atomic-source").string();
		OutputDirText = (Settings.Root.parent_path() / "atomic-source-output").string();
		SourceTargets.assign(Components().size(), true);
		if (!SDL_Init(Settings.Headless ? SDL_INIT_EVENTS : SDL_INIT_VIDEO)) {
			ENGINE_ERROR("SDL_Init: {}", SDL_GetError());
			return false;
		}
		if (!Settings.Headless) {
			Window = SDL_CreateWindow("Atomic installer", Settings.Width, Settings.Height,
									  SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
			if (Window == nullptr) {
				ENGINE_ERROR("SDL_CreateWindow: {}", SDL_GetError());
				return false;
			}
		}
		const unsigned configured = engine::parallel::ConfiguredWorkers();
		engine::parallel::Jobs::Start(configured != 0 ? configured : engine::parallel::WorkersPerHost(1));
		const bool drawable = Renderer.Initialise(Window, 1);
		engine::parallel::Jobs::Stop();
		if (!drawable) return false;

		engine::ui::InterfaceSettings interfaceSettings;
		interfaceSettings.Docking = false;
		interfaceSettings.Scale = Settings.Scale;
		interfaceSettings.DisplayWidth = Settings.Width;
		interfaceSettings.DisplayHeight = Settings.Height;
		if (!Interface.Initialise(Renderer, Window, interfaceSettings)) {
			ENGINE_ERROR("the installer's interface failed to start");
			return false;
		}
		engine::ui::ApplyEditorTheme(Settings.Scale);
		RefreshInstalled();
		return true;
	}

	void InstallerApp::RefreshInstalled() {
		std::string error;
		if (!LoadState(Settings.Root, Installed, error)) {
			ENGINE_WARN("installer: {}", error);
			Installed = InstallState{};
		}
	}

	void InstallerApp::Frame(float frameSeconds) {
		Interface.Begin(frameSeconds);
		Draw();
		Interface.End();
		if (Settings.Headless) return;
		engine::render::View view;
		view.Slot = 0;
		Renderer.Render(std::span<const engine::render::View>(&view, 1), Overlay, nullptr, true, &Interface);
	}

	int InstallerApp::Run() {
		engine::core::FrameClock clock;
		while (!Quit) {
			if (!Settings.Headless) {
				SDL_Event event;
				while (SDL_PollEvent(&event)) {
					Interface.ProcessEvent(event);
					if (event.type == SDL_EVENT_QUIT) Quit = true;
					if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && Window != nullptr &&
						event.window.windowID == SDL_GetWindowID(Window)) {
						Quit = true;
					}
				}
				Renderer.WaitForFrame();
			}
			Frame(clock.Tick());
			++FramesDrawn;
			if (Settings.MaximumFrames >= 0 && FramesDrawn >= Settings.MaximumFrames) break;
			if (Settings.Headless) std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		if (!OpenOnExit.empty()) {
			const std::filesystem::path executable = Settings.Root / OpenOnExit / OpenOnExit;
			if (!LaunchDetached(executable)) {
				ENGINE_WARN("installer: could not open '{}' on exit", OpenOnExit);
			}
		}
		return 0;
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
			const char *choices[] = {"Nothing", "client", "server", "cdn", "studio", "launcher"};
			int current = 0;
			for (int i = 0; i < 6; ++i) {
				if (OpenOnExit == choices[i]) current = i;
			}
			if (ImGui::Combo("Open on exit", &current, choices, 6)) {
				OpenOnExit = current == 0 ? "" : choices[current];
			}
		}
		ImGui::Separator();

		const bool busy = Working.load();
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

		{
			std::lock_guard<std::mutex> lock(JobMutex);
			if (Working.load()) ImGui::Text("Working: %s", JobStatus.c_str());
			if (JobFailed) ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", JobError.c_str());
		}
		ImGui::TextWrapped("%s", Status.c_str());
	}

	void InstallerApp::DrawBuildFromSource() {
		ImGui::TextWrapped(
			"Clone the repository, build the release preset, and package component archives on this machine. "
			"The built archives then install from the Install tab, exactly like a downloaded release."
		);
		ImGui::Separator();
		const bool busy = Working.load();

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
			ImGui::SameLine();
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
		const std::vector<Component> catalogue = Components();
		if (SourceTargets.size() != catalogue.size()) SourceTargets.assign(catalogue.size(), true);
		for (size_t index = 0; index < catalogue.size(); ++index) {
			bool on = SourceTargets[index];
			if (ImGui::Checkbox(catalogue[index].Id.c_str(), &on)) SourceTargets[index] = on;
		}
		if (ImGui::Button("Build from source") && !busy) StartBuild();
		{
			std::lock_guard<std::mutex> lock(JobMutex);
			if (Working.load()) ImGui::Text("Working: %s", JobStatus.c_str());
			if (JobFailed) ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", JobError.c_str());
		}
		ImGui::TextWrapped("%s", Status.c_str());
	}

	void InstallerApp::StartFetch(const std::string &tag) {
		if (Worker.joinable()) Worker.join();
		Working.store(true);
		JobFailed = false;
		{
			std::lock_guard<std::mutex> lock(JobMutex);
			JobStatus = tag.empty() ? "Fetching latest release..." : "Fetching release " + tag + "...";
			JobError.clear();
		}
		Worker = std::thread([this, tag] {
			std::string error;
			std::string body;
			if (!FetchText(tag.empty() ? LatestReleaseUrl(Settings.Repo) : ReleaseUrl(Settings.Repo, tag),
						   body, error)) {
				std::lock_guard<std::mutex> lock(JobMutex);
				JobError = error;
				JobFailed = true;
				Working.store(false);
				return;
			}
			Release release;
			if (!ParseRelease(body, release, error)) {
				std::lock_guard<std::mutex> lock(JobMutex);
				JobError = error;
				JobFailed = true;
				Working.store(false);
				return;
			}
			Manifest manifest;
			bool ok = false;
			for (const ReleaseAsset &asset : release.Assets) {
				if (asset.Name == "manifest.json") {
					std::string text;
					if (FetchText(asset.Url, text, error) && ParseManifest(text, manifest, error)) ok = true;
					break;
				}
			}
			if (!ok) {
				std::map<std::string, std::string> digests;
				for (const ReleaseAsset &asset : release.Assets) {
					if (!asset.Name.ends_with(".sha256")) continue;
					std::string text;
					if (FetchText(asset.Url, text, error)) {
						const std::string digest = ParseSha256Sidecar(text);
						if (!digest.empty()) digests[asset.Name.substr(0, asset.Name.size() - 7)] = digest;
					}
				}
				ok = ComponentsFromRelease(release, Settings.Platform, digests, manifest, error);
			}
			{
				std::lock_guard<std::mutex> lock(JobMutex);
				if (ok) {
					Current = manifest;
					HasManifest = true;
					LocalManifest = false;
					SelectedTag = tag;
					Checked.assign(Current.Components.size(), false);
					for (size_t index = 0; index < Current.Components.size(); ++index) {
						Checked[index] = Installed.Components.count(Current.Components[index].Id) != 0;
					}
					JobStatus = "Release " + manifest.ReleaseTag + " loaded.";
					Status = "Select components and install. The selection can change any time.";
				} else {
					JobError = error;
					JobFailed = true;
				}
			}
			Working.store(false);
		});
	}

	void InstallerApp::StartFetchVersions() {
		if (Worker.joinable()) Worker.join();
		Working.store(true);
		JobFailed = false;
		{
			std::lock_guard<std::mutex> lock(JobMutex);
			JobStatus = "Fetching release versions...";
			JobError.clear();
		}
		Worker = std::thread([this] {
			std::string body, error;
			std::vector<std::string> tags;
			if (FetchText(ReleasesUrl(Settings.Repo), body, error) && ParseReleaseTags(body, tags, error)) {
				std::lock_guard<std::mutex> lock(JobMutex);
				VersionTags = tags;
				JobStatus = "Versions loaded.";
			} else {
				std::lock_guard<std::mutex> lock(JobMutex);
				JobError = error;
				JobFailed = true;
			}
			Working.store(false);
		});
	}

	void InstallerApp::StartInstall() {
		if (Worker.joinable()) Worker.join();
		std::vector<std::string> selected;
		for (size_t index = 0; index < Current.Components.size(); ++index) {
			if (index < Checked.size() && Checked[index]) selected.push_back(Current.Components[index].Id);
		}
		if (selected.empty()) {
			Status = "Select at least one component first.";
			return;
		}
		Working.store(true);
		JobFailed = false;
		const bool local = LocalManifest;
		const std::filesystem::path directory = LocalDirectory;
		Worker = std::thread([this, selected, local, directory] {
			std::string error;
			// A locally built manifest's URLs are bare archive names in the
			// build output; everything else downloads from the release.
			const Downloader downloader = local ? MakeLocalDownloader(directory) : MakeFetchDownloader();
			const bool ok = Install(Current, selected, Settings.Root, downloader,
									[this](const std::string &step) {
										std::lock_guard<std::mutex> lock(JobMutex);
										JobStatus = step;
									},
									error);
			if (ok && DesktopShortcuts) {
				for (const std::string &id : selected) {
					const std::filesystem::path executable = Settings.Root / id / id;
					const Component *component = Find(id);
					std::string shortcutError;
					InstallDesktopShortcut(id, component != nullptr ? component->Label : id, executable,
										   DefaultApplicationsDir(), shortcutError);
				}
			}
			{
				std::lock_guard<std::mutex> lock(JobMutex);
				if (ok) {
					JobStatus = "Install complete.";
					Status = "Installed: " + Current.ReleaseTag;
				} else {
					JobError = error;
					JobFailed = true;
				}
			}
			Working.store(false);
			RefreshInstalled();
		});
	}

	void InstallerApp::StartUninstall() {
		if (Worker.joinable()) Worker.join();
		std::vector<std::string> selected;
		for (size_t index = 0; index < Current.Components.size(); ++index) {
			if (index < Checked.size() && Checked[index]) selected.push_back(Current.Components[index].Id);
		}
		if (selected.empty()) {
			Status = "Select at least one component first.";
			return;
		}
		Working.store(true);
		JobFailed = false;
		Worker = std::thread([this, selected] {
			size_t removed = 0;
			std::string error;
			const bool ok = Uninstall(Settings.Root, selected, removed, error);
			{
				std::lock_guard<std::mutex> lock(JobMutex);
				if (ok) {
					JobStatus = "Removed " + std::to_string(removed) + " component(s).";
					Status = "Removed: " + std::to_string(removed) + " component(s).";
				} else {
					JobError = error;
					JobFailed = true;
				}
			}
			Working.store(false);
			RefreshInstalled();
		});
	}

	void InstallerApp::StartRefreshBranches() {
		if (Worker.joinable()) Worker.join();
		Working.store(true);
		JobFailed = false;
		{
			std::lock_guard<std::mutex> lock(JobMutex);
			JobStatus = "Fetching branches...";
			JobError.clear();
		}
		Worker = std::thread([this] {
			std::vector<std::string> branches;
			std::string error;
			if (ListBranches(Settings.Repo, FetchText, branches, error)) {
				std::lock_guard<std::mutex> lock(JobMutex);
				SourceBranches = branches;
				if (std::find(SourceBranches.begin(), SourceBranches.end(), SourceBranch) ==
					SourceBranches.end()) {
					SourceBranch = std::find(SourceBranches.begin(), SourceBranches.end(), "main") !=
									   SourceBranches.end()
									   ? "main"
									   : SourceBranches.front();
				}
				JobStatus = "Branches loaded.";
			} else {
				std::lock_guard<std::mutex> lock(JobMutex);
				JobError = error;
				JobFailed = true;
			}
			Working.store(false);
		});
	}

	void InstallerApp::StartBuild() {
		if (Worker.joinable()) Worker.join();
		BuildRequest request;
		request.Repo = Settings.Repo;
		request.Branch = SourceBranch;
		request.Commit = SourceCommit;
		request.SourceDir = SourceDirText;
		request.OutputDir = OutputDirText;
		request.Platform = Settings.Platform;
		const std::vector<Component> catalogue = Components();
		if (SourceTargets.size() != catalogue.size()) SourceTargets.assign(catalogue.size(), true);
		for (size_t index = 0; index < catalogue.size(); ++index) {
			if (SourceTargets[index]) request.Targets.push_back(catalogue[index].Id);
		}
		if (request.Targets.empty()) {
			Status = "Select at least one component to build.";
			return;
		}
		Working.store(true);
		JobFailed = false;
		{
			std::lock_guard<std::mutex> lock(JobMutex);
			JobStatus = "Building from source...";
			JobError.clear();
		}
		Worker = std::thread([this, request] {
			BuildRequest build = request;
			std::string error;
			if (build.Commit.empty()) {
				std::lock_guard<std::mutex> lock(JobMutex);
				JobStatus = "Resolving the latest commit on " + build.Branch + "...";
				std::string commit;
				if (!LatestCommit(build.Repo, build.Branch, FetchText, commit, error)) {
					std::lock_guard<std::mutex> lock(JobMutex);
					JobError = error;
					JobFailed = true;
					Working.store(false);
					return;
				}
				build.Commit = commit;
			}
			if (!BuildFromSource(build, MakeProcessRunner(), error)) {
				std::lock_guard<std::mutex> lock(JobMutex);
				JobError = error;
				JobFailed = true;
				Working.store(false);
				return;
			}
			std::string version;
			if (!ReadVersion(build.SourceDir, version, error) ||
				!ManifestFromLocalArchives(build.OutputDir, version, build.Platform, Current, error)) {
				std::lock_guard<std::mutex> lock(JobMutex);
				JobError = error;
				JobFailed = true;
				Working.store(false);
				return;
			}
			{
				std::lock_guard<std::mutex> lock(JobMutex);
				HasManifest = true;
				LocalManifest = true;
				LocalDirectory = build.OutputDir;
				Checked.assign(Current.Components.size(), false);
				for (size_t index = 0; index < Current.Components.size(); ++index) {
					Checked[index] = Installed.Components.count(Current.Components[index].Id) != 0;
				}
				JobStatus = "Built " + version + " from source.";
				Status = "Built " + version + " from source. Select components on the Install tab to install them.";
			}
			Working.store(false);
		});
	}
}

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

#include <installer/Catalogue.hpp>
#include <installer/Installer.hpp>
#include <installer/Shortcuts.hpp>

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
		ImGui::Begin("Atomic installer");
		ImGui::Text("Install only what you need. Change the selection any time.");
		ImGui::Separator();
		char repoBuffer[128];
		std::strncpy(repoBuffer, Settings.Repo.c_str(), sizeof(repoBuffer) - 1);
		repoBuffer[sizeof(repoBuffer) - 1] = '\0';
		if (ImGui::InputText("GitHub repository", repoBuffer, sizeof(repoBuffer))) {
			Settings.Repo = repoBuffer;
			HasManifest = false;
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
		if (ImGui::Button("Check for releases") && !busy) StartFetch();
		ImGui::SameLine();
		if (ImGui::Button("Install / Update selected") && !busy && HasManifest) StartInstall();
		ImGui::SameLine();
		if (ImGui::Button("Remove selected") && !busy) StartUninstall();

		if (HasManifest) {
			ImGui::Text("Release %s (%s)", Current.ReleaseTag.c_str(), Current.Version.c_str());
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
		ImGui::End();
	}

	void InstallerApp::StartFetch() {
		if (Worker.joinable()) Worker.join();
		Working.store(true);
		JobFailed = false;
		{
			std::lock_guard<std::mutex> lock(JobMutex);
			JobStatus = "Fetching latest release...";
			JobError.clear();
		}
		Worker = std::thread([this] {
			std::string error;
			std::string body;
			if (!FetchText(LatestReleaseUrl(Settings.Repo), body, error)) {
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
		Worker = std::thread([this, selected] {
			std::string error;
			const bool ok = Install(Current, selected, Settings.Root, MakeFetchDownloader(),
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
}

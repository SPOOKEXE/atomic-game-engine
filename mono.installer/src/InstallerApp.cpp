#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <imgui.h>
#include <installer/BuildFromSource.hpp>
#include <installer/Catalogue.hpp>
#include <installer/Installer.hpp>
#include <installer/InstallerApp.hpp>
#include <installer/Shortcuts.hpp>
#include <utility>

namespace installer {
	namespace {

		const ImVec4 FAULT(1.0f, 0.4f, 0.4f, 1.0f);

		// Where the fields beside the labels begin, in letters.
		constexpr float LABEL_WIDTH = 9.0f;

		// Starts one line of the form: the label, then room for a field that
		// leaves `after` pixels free at the right.
		void Label(const char *label, float after = 0.0f) {
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("%s", label);
			ImGui::SameLine(ImGui::GetFontSize() * LABEL_WIDTH);
			ImGui::SetNextItemWidth(after > 0.0f ? -after : -FLT_MIN);
		}

		// Returns true once the user has finished a change, not at every letter.
		bool TextField(const char *id, std::string &text) {
			char buffer[1024];
			std::snprintf(buffer, sizeof(buffer), "%s", text.c_str());
			if (ImGui::InputText(id, buffer, sizeof(buffer))) text = buffer;
			if (!ImGui::IsItemDeactivatedAfterEdit()) return false;
			// What a paste brings along.
			text.erase(0, std::min(text.find_first_not_of(" \t\r\n"), text.size()));
			text.erase(text.find_last_not_of(" \t\r\n") + 1);
			return true;
		}

		// The width of a button with this caption and the gap before it.
		float ButtonRoom(const char *caption) {
			const ImGuiStyle &style = ImGui::GetStyle();
			return ImGui::CalcTextSize(caption).x + style.FramePadding.x * 2.0f + style.ItemSpacing.x;
		}

		std::string Megabytes(uint64_t bytes) {
			char text[32];
			std::snprintf(text, sizeof(text), "%.0f MB", std::max(1.0, static_cast<double>(bytes) / 1e6));
			return text;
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
		StopJob();
		if (Worker.joinable()) Worker.join();
	}

	bool InstallerApp::Initialise(const Options &options, std::string &error) {
		Settings = options;
		if (Settings.Platform.empty()) Settings.Platform = DetectPlatform();
		Settings.Root = Settings.Root.empty() ? DefaultRoot() : std::filesystem::absolute(Settings.Root);
		RootText = Settings.Root.string();
		SourceDirText = (Settings.Root.parent_path() / "atomic-source").string();
		OutputDirText = (Settings.Root.parent_path() / "atomic-source-output").string();
		for (const Component &component : Components())
			SourceTargets.insert(component.Id);
		if (!View.Open(
				"Atomic installer", Settings.Width, Settings.Height, Settings.Scale, Settings.Headless, error
			)) {
			return false;
		}
		Ask = MakeNetworkAsker([this] { return Stopping.load(); });
		ReadInstalled();
		for (const auto &[id, record] : Installed.Components)
			Ticked.insert(id);
		// A run that only checks the window asks nobody for anything.
		if (!Settings.Headless) StartRefresh();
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
		Stopping = false;
		DoneBytes = 0;
		TotalBytes = 0;
		JobStatus = status;
		JobError.clear();
		Status.clear();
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
		DoneBytes = 0;
		TotalBytes = 0;
		std::lock_guard<std::mutex> lock(JobMutex);
		JobStatus = status;
	}

	void InstallerApp::Offer(const Manifest &manifest) {
		Current = manifest;
		HasManifest = true;
	}

	void InstallerApp::StopJob() {
		Stopping = true;
	}

	std::vector<std::string>
	InstallerApp::Selection(const std::function<bool(const std::string &id)> &wanted) const {
		std::vector<std::string> selected;
		for (const Component &component : Components()) {
			if (Ticked.contains(component.Id) && wanted(component.Id)) selected.push_back(component.Id);
		}
		return selected;
	}

	void InstallerApp::ReadInstalled() {
		Installed = StateOf(Settings.Root);
		if (!Installed.Components.contains(OpenOnExit)) OpenOnExit.clear();
	}

	void InstallerApp::Draw() {
		// The panel fills the window: the installer is one screen, not a
		// floating card over an empty desktop.
		const ImVec2 display = ImGui::GetIO().DisplaySize;
		ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
		ImGui::SetNextWindowSize(display);
		ImGui::Begin(
			"Atomic installer",
			nullptr,
			ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove
		);
		if (ImGui::BeginTabBar("Installer tabs")) {
			const ImGuiTabItemFlags bring =
				std::exchange(ShowInstallTab, false) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
			if (ImGui::BeginTabItem("Install", nullptr, bring)) {
				// Scrolls by itself, so that a small window still reaches the end.
				ImGui::BeginChild("Install form");
				DrawInstall();
				ImGui::EndChild();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Build from Source")) {
				ImGui::BeginChild("Build form");
				DrawBuildFromSource();
				ImGui::EndChild();
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
		ImGui::End();
	}

	void InstallerApp::DrawInstall() {
		ImGui::BeginDisabled(Working);
		Label("Repository");
		if (TextField("##repository", Settings.Repo)) StartRefresh();

		Label("Folder");
		if (TextField("##folder", RootText) && !RootText.empty()) {
			Settings.Root = std::filesystem::absolute(RootText);
			ReadInstalled();
		}

		Label("Release", ButtonRoom("Refresh"));
		const std::string shown = LocalManifest			? "Built from source: " + Current.Version
								  : SelectedTag.empty() ? "None"
														: SelectedTag;
		const Release *chosen = nullptr;
		if (ImGui::BeginCombo("##release", shown.c_str())) {
			for (const Release &release : Releases) {
				if (ImGui::Selectable(release.Tag.c_str(), !LocalManifest && release.Tag == SelectedTag)) {
					chosen = &release;
				}
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		if (ImGui::Button("Refresh")) {
			StartRefresh();
		} else if (chosen != nullptr) {
			StartSelect(*chosen);
		}
		ImGui::Spacing();
		DrawComponents();
		ImGui::Spacing();
		ImGui::EndDisabled();
		DrawActions();
		DrawJob();
	}

	void InstallerApp::DrawComponents() {
		const ImGuiTableFlags flags =
			ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_PadOuterX | ImGuiTableFlags_SizingFixedFit;
		if (!ImGui::BeginTable("Components", 5, flags)) return;
		ImGui::TableSetupColumn("Component");
		ImGui::TableSetupColumn("What it is for", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Download");
		ImGui::TableSetupColumn("State");
		ImGui::TableSetupColumn("##open");
		ImGui::TableHeadersRow();
		for (const Component &component : Components()) {
			const ManifestComponent *offer = HasManifest ? FindOffer(Current, component.Id) : nullptr;
			const bool isInstalled = Installed.Components.contains(component.Id);
			ImGui::PushID(component.Id.c_str());
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::BeginDisabled(offer == nullptr && !isInstalled);
			bool ticked = Ticked.contains(component.Id);
			if (ImGui::Checkbox(component.Label.c_str(), &ticked)) {
				if (ticked) {
					Ticked.insert(component.Id);
				} else {
					Ticked.erase(component.Id);
				}
			}
			ImGui::EndDisabled();
			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
			ImGui::TextWrapped("%s", component.Blurb.c_str());
			ImGui::PopStyleColor();
			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			if (offer != nullptr) {
				// Several rows of an old release are one download.
				const std::string size = Megabytes(offer->Size) + (offer->Folder.empty() ? "" : " shared");
				ImGui::TextUnformatted(size.c_str());
			}
			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(
				DescribeComponent(Installed, HasManifest ? &Current : nullptr, component.Id).c_str()
			);
			ImGui::TableNextColumn();
			if (isInstalled && HasWindow(component.Id) && ImGui::Button("Open")) {
				JobError.clear();
				Status.clear();
				const std::filesystem::path program = ExecutableOf(Settings.Root, component.Id);
				if (!LaunchDetached(program)) JobError = "cannot start " + program.string();
			}
			ImGui::PopID();
		}
		ImGui::EndTable();
	}

	void InstallerApp::DrawActions() {
		const std::vector<std::string> offered = Selection([this](const std::string &id) {
			return HasManifest && FindOffer(Current, id) != nullptr;
		});
		const std::vector<std::string> present =
			Selection([this](const std::string &id) { return Installed.Components.contains(id); });
		ImGui::BeginDisabled(Working || offered.empty());
		const bool install = ImGui::Button("Install selected");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(Working || present.empty());
		const bool remove = ImGui::Button("Remove selected");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(Working);
		ImGui::Checkbox("Make shortcuts", &DesktopShortcuts);
		ImGui::SameLine();
		ImGui::TextDisabled("Open on exit");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
		const Component *opening = Find(OpenOnExit);
		if (ImGui::BeginCombo("##open-on-exit", opening == nullptr ? "Nothing" : opening->Label.c_str())) {
			if (ImGui::Selectable("Nothing", OpenOnExit.empty())) OpenOnExit.clear();
			for (const Component &component : Components()) {
				if (!Installed.Components.contains(component.Id) || !HasWindow(component.Id)) continue;
				if (ImGui::Selectable(component.Label.c_str(), OpenOnExit == component.Id))
					OpenOnExit = component.Id;
			}
			ImGui::EndCombo();
		}
		ImGui::EndDisabled();
		if (install) {
			StartInstall(offered);
		} else if (remove) {
			StartUninstall(present);
		}
	}

	void InstallerApp::DrawJob() {
		ImGui::Spacing();
		if (Working) {
			ImGui::TextWrapped("%s", JobStatus.c_str());
			const uint64_t total = TotalBytes;
			const uint64_t done = DoneBytes;
			// Drawn empty while there is nothing to count, so that the button beside
			// it stays where it is.
			const float part =
				total == 0 ? 0.0f
						   : static_cast<float>(static_cast<double>(done) / static_cast<double>(total));
			const std::string words = total == 0 ? "" : Megabytes(done) + " of " + Megabytes(total);
			ImGui::ProgressBar(part, ImVec2(-ButtonRoom("Cancel"), 0.0f), words.c_str());
			ImGui::SameLine();
			ImGui::BeginDisabled(Stopping);
			if (ImGui::Button("Cancel")) StopJob();
			ImGui::EndDisabled();
		}
		if (!JobError.empty()) {
			ImGui::PushStyleColor(
				ImGuiCol_Text, JobError == CANCELLED ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : FAULT
			);
			ImGui::TextWrapped("%s", JobError.c_str());
			ImGui::PopStyleColor();
		}
		if (!Status.empty()) ImGui::TextWrapped("%s", Status.c_str());
	}

	void InstallerApp::DrawBuildFromSource() {
		if (!AskedForBranches && !Working && !Settings.Headless) {
			AskedForBranches = true;
			StartRefreshBranches();
		}
		ImGui::TextWrapped(
			"Clones the repository and builds its programs on this machine. It needs git, CMake, Python and "
			"a C++ "
			"compiler, and about 15 GB of disk. What it built can then be installed on the Install tab."
		);
		ImGui::Spacing();
		ImGui::BeginDisabled(Working);
		Label("Branch", ButtonRoom("Refresh"));
		if (ImGui::BeginCombo(
				"##branch", SourceBranch.empty() ? "The repository's default" : SourceBranch.c_str()
			)) {
			for (const std::string &branch : SourceBranches) {
				if (ImGui::Selectable(branch.c_str(), branch == SourceBranch)) SourceBranch = branch;
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		const bool refresh = ImGui::Button("Refresh");
		Label("Commit");
		TextField("##commit", SourceCommit);
		if (SourceCommit.empty() && !ImGui::IsItemActive()) {
			const ImVec2 corner = ImGui::GetItemRectMin();
			const ImVec2 padding = ImGui::GetStyle().FramePadding;
			ImGui::GetWindowDrawList()->AddText(
				ImVec2(corner.x + padding.x, corner.y + padding.y),
				ImGui::GetColorU32(ImGuiCol_TextDisabled),
				"The latest on the branch"
			);
		}
		Label("Source");
		TextField("##source", SourceDirText);
		Label("Output");
		TextField("##output", OutputDirText);
		ImGui::Spacing();
		for (const Component &component : Components()) {
			bool on = SourceTargets.contains(component.Id);
			if (ImGui::Checkbox(component.Label.c_str(), &on)) {
				if (on) {
					SourceTargets.insert(component.Id);
				} else {
					SourceTargets.erase(component.Id);
				}
			}
			ImGui::SameLine();
		}
		ImGui::NewLine();
		ImGui::Spacing();
		ImGui::EndDisabled();
		ImGui::BeginDisabled(
			Working || SourceTargets.empty() || SourceDirText.empty() || OutputDirText.empty()
		);
		const bool build = ImGui::Button("Build from source");
		ImGui::EndDisabled();
		DrawJob();
		if (refresh) {
			StartRefreshBranches();
		} else if (build) {
			StartBuild();
		}
	}

	void InstallerApp::StartRefresh() {
		// What one repository offers is never offered for another.
		Releases.clear();
		SelectedTag.clear();
		SourceBranches.clear();
		SourceBranch.clear();
		AskedForBranches = false;
		HasManifest = false;
		LocalManifest = false;
		RunJob(
			"Reading the releases of " + Settings.Repo,
			[this, repo = Settings.Repo, platform = Settings.Platform](std::string &error) -> Changes {
				const TextFetcher fetch = MakeTextFetcher(Ask);
				std::vector<Release> releases;
				if (!FetchReleases(repo, platform, fetch, releases, error)) return {};
				Manifest manifest;
				const bool loaded = LoadManifest(releases.front(), platform, fetch, manifest, error);
				return [this, releases, manifest, loaded] {
					Releases = releases;
					SelectedTag = releases.front().Tag;
					if (loaded) Offer(manifest);
				};
			}
		);
	}

	void InstallerApp::StartSelect(const Release &release) {
		// At once, so that the rows never show one release under the name of another.
		SelectedTag = release.Tag;
		HasManifest = false;
		LocalManifest = false;
		RunJob(
			"Reading release " + release.Tag,
			[this, release, platform = Settings.Platform](std::string &error) -> Changes {
				Manifest manifest;
				if (!LoadManifest(release, platform, MakeTextFetcher(Ask), manifest, error)) return {};
				return [this, manifest] { Offer(manifest); };
			}
		);
	}

	void InstallerApp::StartInstall(const std::vector<std::string> &ids) {
		// A locally built manifest's URLs are bare archive names in the build
		// output; everything else downloads from the release.
		const Downloader downloader = LocalManifest ? MakeLocalDownloader(LocalDirectory)
													: MakeFileFetcher(
														  Ask,
														  {.Progress =
															   [this](uint64_t done, uint64_t total) {
																   DoneBytes = done;
																   TotalBytes = total;
															   },
														   .Cancelled = [this] { return Stopping.load(); }}
													  );
		RunJob(
			"Installing",
			[this, ids, downloader, manifest = Current, root = Settings.Root, shortcuts = DesktopShortcuts](
				std::string &error
			) -> Changes {
				const bool ok = Install(
					manifest, ids, root, downloader, [this](const std::string &step) { Report(step); }, error
				);
				const InstallState state = StateOf(root);
				std::string status = "Installed " + manifest.Version + " in " + root.string();
				if (ok && shortcuts) {
					for (const std::string &id : ids) {
						std::string problem;
						if (!InstallDesktopShortcut(
								id, Find(id)->Label, ExecutableOf(root, id), DefaultApplicationsDir(), problem
							)) {
							status += "\nNo shortcut: " + problem;
						}
					}
				}
				// Components that landed before a failure are recorded, so the
				// list is read again either way.
				return [this, ok, status, state] {
					Installed = state;
					if (ok) Status = status;
				};
			}
		);
	}

	void InstallerApp::StartUninstall(const std::vector<std::string> &ids) {
		RunJob("Removing", [this, ids, root = Settings.Root](std::string &error) -> Changes {
			size_t removed = 0;
			const bool ok = Uninstall(root, ids, removed, error);
			if (ok) {
				for (const std::string &id : ids)
					RemoveDesktopShortcut(id, DefaultApplicationsDir());
			}
			return [this, ok, removed] {
				ReadInstalled();
				if (ok)
					Status =
						"Removed " + std::to_string(removed) + (removed == 1 ? " component" : " components");
			};
		});
	}

	void InstallerApp::StartRefreshBranches() {
		RunJob(
			"Reading the branches of " + Settings.Repo,
			[this, repo = Settings.Repo](std::string &error) -> Changes {
				std::vector<std::string> branches;
				if (!ListBranches(repo, MakeTextFetcher(Ask), branches, error)) return {};
				return [this, branches] {
					const auto has = [&branches](const std::string &name) {
						return std::find(branches.begin(), branches.end(), name) != branches.end();
					};
					SourceBranches = branches;
					if (!has(SourceBranch)) SourceBranch = has("main") ? "main" : "";
				};
			}
		);
	}

	void InstallerApp::StartBuild() {
		BuildRequest request;
		request.Repo = Settings.Repo;
		request.Branch = SourceBranch;
		request.Commit = SourceCommit;
		request.SourceDir = std::filesystem::absolute(SourceDirText);
		request.OutputDir = std::filesystem::absolute(OutputDirText);
		request.Platform = Settings.Platform;
		for (const Component &component : Components()) {
			if (SourceTargets.contains(component.Id)) request.Targets.push_back(component.Id);
		}
		RunJob("Building from source", [this, request](std::string &error) -> Changes {
			const CommandRunner runner = MakeProcessRunner(
				{.Log = request.OutputDir / "build.log",
				 .Line = [this](
							 const std::string &line
						 ) { Report("Building from source, which can take an hour or more\n" + line); },
				 .Cancelled = [this] { return Stopping.load(); }}
			);
			std::string version;
			Manifest manifest;
			if (!BuildFromSource(request, runner, error) || !ReadVersion(request.SourceDir, version, error) ||
				!ManifestFromLocalArchives(request.OutputDir, version, request.Platform, manifest, error)) {
				return {};
			}
			return [this, manifest, version, directory = request.OutputDir] {
				Offer(manifest);
				LocalManifest = true;
				LocalDirectory = directory;
				ShowInstallTab = true;
				Status = "Built " + version + ". Select what to install from it.";
			};
		});
	}
}

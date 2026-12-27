#pragma once

// The window: a checkbox per component, a release to check, an install
// root, and the two buttons that act on the selection.
//
// Fetching a release and installing components run on a worker thread so
// the window keeps drawing while a download is in flight; the UI only
// reads the job's status under a mutex. Everything below this file is
// headless-testable; this one is only the window over it.
//
// @tier L13 · client
// @since v0.29

#include <engine/render/Renderer.hpp>
#include <engine/ui/Interface.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <installer/Installer.hpp>
#include <installer/Releases.hpp>

struct SDL_Window;

namespace installer {

	// How one run of the installer is set up.
	struct Options {
		int Width = 900;
		int Height = 640;
		float Scale = 1.0f;
		std::string Repo = "SPOOKEXE/atomic-game-engine";
		std::filesystem::path Root;
		std::string Platform;
		bool Headless = false;
		int64_t MaximumFrames = -1;
	};

	// The installer's window and its background job.
	class InstallerApp {
	  public:
		InstallerApp();
		~InstallerApp();

		InstallerApp(const InstallerApp &) = delete;
		InstallerApp &operator=(const InstallerApp &) = delete;

		bool Initialise(const Options &options);
		int Run();

	  private:
		void Frame(float frameSeconds);
		void Draw();
		void DrawInstall();
		void DrawBuildFromSource();
		void StartFetch(const std::string &tag = "");
		void StartFetchVersions();
		void StartInstall();
		void StartUninstall();
		void StartRefreshBranches();
		void StartBuild();
		void RefreshInstalled();

		Options Settings;
		SDL_Window *Window = nullptr;
		engine::render::Renderer Renderer;
		engine::render::OverlayImage Overlay;
		engine::ui::Interface Interface;

		Manifest Current;
		bool HasManifest = false;
		// A manifest produced by a local build rather than fetched: its
		// component URLs are bare archive names in `LocalDirectory`, and the
		// install uses the local downloader instead of the network.
		bool LocalManifest = false;
		std::filesystem::path LocalDirectory;
		bool DesktopShortcuts = true;
		std::string OpenOnExit;
		std::vector<bool> Checked;
		InstallState Installed;
		std::string Status = "Check for the latest release to see what can be installed.";
		std::string Failure;

		// Release versions offered by the main tab's selector.
		std::vector<std::string> VersionTags;
		std::string SelectedTag;

		// Build-from-Source tab state. The branch list and the latest
		// commit are fetched from the GitHub API; a blank commit means
		// "latest on the branch".
		std::vector<std::string> SourceBranches;
		std::string SourceBranch;
		std::string SourceCommit;
		std::string SourceDirText;
		std::string OutputDirText;
		std::vector<bool> SourceTargets;

		std::thread Worker;
		std::atomic<bool> Working{false};
		std::mutex JobMutex;
		std::string JobStatus;
		std::string JobError;
		bool JobFailed = false;

		int64_t FramesDrawn = 0;
		bool Quit = false;
	};
}

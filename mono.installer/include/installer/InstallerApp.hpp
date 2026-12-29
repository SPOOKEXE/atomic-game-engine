#pragma once

// The window: a checkbox per component, a release to check, an install
// root, and the two buttons that act on the selection.
//
// Fetching a release and installing components run on a worker thread so
// the window keeps drawing while a download is in flight. A job owns copies
// of what it reads and hands back what to change, and the change is made
// under the mutex a frame draws under. Everything below this file is
// headless-testable; this one is only the window over it.
//
// @tier L13 · client
// @since v0.29

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <installer/Installer.hpp>
#include <installer/Releases.hpp>
#include <installer/Window.hpp>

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

		// @param error Why the window could not open.
		bool Initialise(const Options &options, std::string &error);
		int Run();

	  private:
		// What a finished job changes. Run under `JobMutex`. A job that failed
		// may still return one, for what it did before it stopped.
		using Changes = std::function<void()>;

		// Runs `job` on the worker. Called from a frame, so `JobMutex` is held.
		// A job touches no member itself, fills `error` when it fails, and
		// must not hold the mutex across anything slow.
		void RunJob(const std::string &status, std::function<Changes(std::string &error)> job);

		// Replaces the words shown beside "Working". Safe from the worker.
		void Report(const std::string &status);

		// Makes `manifest` the one on offer, with what is installed ticked.
		void Offer(const Manifest &manifest);

		// The ids of the ticked components, or a message when there are none.
		std::vector<std::string> Selection();

		void DrawJob();
		void Draw();
		void DrawInstall();
		void DrawBuildFromSource();
		void StartFetch(const std::string &tag = "");
		void StartFetchVersions();
		void StartInstall();
		void StartUninstall();
		void StartRefreshBranches();
		void StartBuild();

		Options Settings;
		Window View;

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

		// Guards every member above that a frame draws, and the four below. The
		// worker clears `Working` under it as its last act, so joining a worker
		// that is not working never waits.
		std::mutex JobMutex;
		std::thread Worker;
		bool Working = false;
		std::string JobStatus;
		std::string JobError;

		int64_t FramesDrawn = 0;
	};
}

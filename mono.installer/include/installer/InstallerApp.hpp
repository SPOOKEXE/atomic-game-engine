#pragma once

// The window: a row per component with a checkbox, the release and the folder
// they come from and go to, and the buttons that act on the ticked rows.
//
// Fetching a release, installing and building run on a worker thread so the
// window keeps drawing and can stop them. A job owns copies of what it reads and
// hands back what to change, and the change is made under the mutex a frame
// draws under. Everything below this file is headless-testable; this one is only
// the window over it.
//
// @tier L13 · client
// @since v0.29

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <installer/Download.hpp>
#include <installer/Installer.hpp>
#include <installer/Releases.hpp>
#include <installer/Window.hpp>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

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

		// Replaces the words that say what the job is doing. Safe from the worker.
		void Report(const std::string &status);

		// Makes `manifest` the one on offer, with what is installed ticked.
		void Offer(const Manifest &manifest);

		// Asks the running job to end. It does so at its next piece or step.
		void StopJob();

		// The ids of the ticked rows that `wanted` accepts.
		std::vector<std::string> Selection(const std::function<bool(const std::string &id)> &wanted) const;

		void Draw();
		void DrawInstall();
		void DrawComponents();
		void DrawActions();
		void DrawJob();
		void DrawBuildFromSource();

		// Reads what is in the install folder.
		void ReadInstalled();

		// Reads the release list and then the newest release.
		void StartRefresh();
		void StartSelect(const Release &release);
		void StartInstall(const std::vector<std::string> &ids);
		void StartUninstall(const std::vector<std::string> &ids);
		void StartRefreshBranches();
		void StartBuild();

		Options Settings;
		Window View;

		// The releases with something for this platform, newest first, and the tag
		// the selector shows.
		std::vector<Release> Releases;
		std::string SelectedTag;

		// What the selected release offers, once it is known.
		Manifest Current;
		bool HasManifest = false;
		// A manifest produced by a local build rather than fetched: its
		// component URLs are bare archive names in `LocalDirectory`, and the
		// install uses the local downloader instead of the network.
		bool LocalManifest = false;
		std::filesystem::path LocalDirectory;

		std::string RootText;
		bool DesktopShortcuts = true;
		std::string OpenOnExit;
		std::set<std::string> Ticked;
		InstallState Installed;
		std::string Status;

		// Build from Source tab state. A blank commit means the latest on the
		// branch.
		bool AskedForBranches = false;
		bool ShowInstallTab = false;
		std::vector<std::string> SourceBranches;
		std::string SourceBranch;
		std::string SourceCommit;
		std::string SourceDirText;
		std::string OutputDirText;
		std::set<std::string> SourceTargets;

		// Guards every member above that a frame draws, and the four below. The
		// worker clears `Working` under it as its last act, so joining a worker
		// that is not working never waits.
		std::mutex JobMutex;
		std::thread Worker;
		bool Working = false;
		std::string JobStatus;
		std::string JobError;

		// How far the running download is, and whether the job should end.
		std::atomic<uint64_t> DoneBytes{0};
		std::atomic<uint64_t> TotalBytes{0};
		std::atomic<bool> Stopping{false};

		// One client for every request. The worker's.
		Asker Ask;

		int64_t FramesDrawn = 0;
	};
}

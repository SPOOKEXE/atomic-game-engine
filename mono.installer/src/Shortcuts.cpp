#include <installer/Shortcuts.hpp>

#include <fstream>

#if defined(_WIN32)
#	include <windows.h>
#else
#	include <cstdlib>
#	include <unistd.h>
#endif

namespace installer {
	namespace {

		std::filesystem::path HomeDirectory() {
			// arch-waiver environment-read: the user's home folder
			if (const char *home = std::getenv("HOME")) return home;
			// arch-waiver environment-read: the user's home folder
			if (const char *profile = std::getenv("USERPROFILE")) return profile;
			return std::filesystem::current_path();
		}

	} // namespace

	std::string DesktopEntryContent(const std::string &id, const std::string &label,
									const std::filesystem::path &executable) {
		if (!std::filesystem::exists(executable)) return {};
		return "[Desktop Entry]\n"
			   "Type=Application\n"
			   "Name=Atomic " +
			label + "\n"
				   "Comment=Atomic " +
			label + "\n"
					"Exec=\"" +
			executable.string() + "\"\n"
								  "Terminal=false\n"
								  "Categories=Game;\n"
								  "X-Atomic-Component=" +
			id + "\n";
	}

	bool InstallDesktopShortcut(const std::string &id, const std::string &label,
								const std::filesystem::path &executable, const std::filesystem::path &applicationsDir,
								std::string &error) {
		const std::string content = DesktopEntryContent(id, label, executable);
		if (content.empty()) {
			error = "no executable at " + executable.string() + " for shortcut '" + id + "'";
			return false;
		}
		std::error_code ignored;
		std::filesystem::create_directories(applicationsDir, ignored);
		const std::filesystem::path target = applicationsDir / ("atomic-" + id + ".desktop");
		std::ofstream out(target, std::ios::trunc);
		if (!out) {
			error = "cannot write shortcut " + target.string();
			return false;
		}
		out << content;
		return static_cast<bool>(out);
	}

	bool LaunchDetached(const std::filesystem::path &executable) {
		if (!std::filesystem::exists(executable)) return false;
#if defined(_WIN32)
		STARTUPINFO info{};
		info.cb = sizeof(info);
		PROCESS_INFORMATION process{};
		const std::string command = "\"" + executable.string() + "\"";
		return CreateProcessA(nullptr, const_cast<char *>(command.c_str()), nullptr, nullptr, FALSE,
							  DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &info, &process) != 0 &&
			   CloseHandle(process.hProcess) && CloseHandle(process.hThread);
#else
		const pid_t pid = fork();
		if (pid < 0) return false;
		if (pid == 0) {
			setsid();
			execl(executable.c_str(), executable.filename().c_str(), static_cast<char *>(nullptr));
			_exit(127);
		}
		return true;
#endif
	}

	std::filesystem::path DefaultApplicationsDir() {
#if defined(__linux__)
		// arch-waiver environment-read: the desktop's own folder for programs
		if (const char *xdg = std::getenv("XDG_DATA_HOME")) return std::filesystem::path(xdg) / "applications";
		return HomeDirectory() / ".local" / "share" / "applications";
#else
		return HomeDirectory() / ".atomic" / "shortcuts";
#endif
	}
}

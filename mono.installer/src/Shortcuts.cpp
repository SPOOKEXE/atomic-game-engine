#include <installer/Shortcuts.hpp>

#include <fstream>

#if defined(_WIN32)
#	include <windows.h>
#	include <knownfolders.h>
#	include <objbase.h>
#	include <shlobj.h>
#else
#	include <cstdlib>
#	include <unistd.h>
#endif

namespace installer {
	namespace {

#if defined(_WIN32)
		// Writes a shell link through COM, the only documented way to make one.
		bool WriteShellLink(const std::filesystem::path &executable, const std::filesystem::path &target) {
			const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
			bool written = false;
			IShellLinkW *link = nullptr;
			if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
										   reinterpret_cast<void **>(&link)))) {
				IPersistFile *file = nullptr;
				if (SUCCEEDED(link->SetPath(executable.c_str())) &&
					SUCCEEDED(link->SetWorkingDirectory(executable.parent_path().c_str())) &&
					SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void **>(&file)))) {
					written = SUCCEEDED(file->Save(target.c_str(), TRUE));
					file->Release();
				}
				link->Release();
			}
			if (SUCCEEDED(apartment)) CoUninitialize();
			return written;
		}
#endif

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
#if defined(_WIN32)
		const std::filesystem::path target = applicationsDir / ("Atomic " + label + ".lnk");
		const bool written = WriteShellLink(executable, target);
#else
		const std::filesystem::path target = applicationsDir / ("atomic-" + id + ".desktop");
		std::ofstream out(target, std::ios::trunc);
		out << content;
		out.close();
		const bool written = static_cast<bool>(out);
#endif
		if (!written) error = "cannot write shortcut " + target.string();
		return written;
	}

	bool LaunchDetached(const std::filesystem::path &executable) {
		if (!std::filesystem::exists(executable)) return false;
#if defined(_WIN32)
		STARTUPINFOW info{};
		info.cb = sizeof(info);
		PROCESS_INFORMATION process{};
		// Wide, so an install under a user name outside the ANSI code page starts.
		std::wstring command = L"\"" + executable.wstring() + L"\"";
		return CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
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
#elif defined(_WIN32)
		// Asked for rather than built from the profile folder: OneDrive moves it.
		PWSTR desktop = nullptr;
		std::filesystem::path found = HomeDirectory() / "Desktop";
		if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktop))) found = desktop;
		CoTaskMemFree(desktop);
		return found;
#else
		return HomeDirectory() / ".atomic" / "shortcuts";
#endif
	}
}

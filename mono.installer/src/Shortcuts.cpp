#include <fstream>
#include <installer/Catalogue.hpp>
#include <installer/Shortcuts.hpp>

#if defined(_WIN32)
// clang-format off: the others need what the first one defines.
#include <windows.h>
#include <knownfolders.h>
#include <objbase.h>
#include <shlobj.h>
// clang-format on
#else
#include <cstdlib>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace installer {
	namespace {

#if defined(_WIN32)
		// Writes a shell link through COM, the only documented way to make one.
		bool WriteShellLink(const std::filesystem::path &executable, const std::filesystem::path &target) {
			const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
			bool written = false;
			IShellLinkW *link = nullptr;
			if (SUCCEEDED(CoCreateInstance(
					CLSID_ShellLink,
					nullptr,
					CLSCTX_INPROC_SERVER,
					IID_IShellLinkW,
					reinterpret_cast<void **>(&link)
				))) {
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

		// Where the shortcut for one component is.
		std::filesystem::path ShortcutPath(
			const std::string &id, const std::string &label, const std::filesystem::path &applicationsDir
		) {
#if defined(_WIN32)
			static_cast<void>(id);
			return applicationsDir / ("Atomic " + label + ".lnk");
#elif defined(__APPLE__)
			static_cast<void>(id);
			return applicationsDir / ("Atomic " + label + ".command");
#else
			static_cast<void>(label);
			return applicationsDir / ("atomic-" + id + ".desktop");
#endif
		}

		std::filesystem::path HomeDirectory() {
			// arch-waiver environment-read: the user's home folder
			if (const char *home = std::getenv("HOME")) return home;
			// arch-waiver environment-read: the user's home folder
			if (const char *profile = std::getenv("USERPROFILE")) return profile;
			return std::filesystem::current_path();
		}

	} // namespace

	bool HasWindow(const std::string &id) {
		return id != "server" && id != "cdn";
	}

	std::string DesktopEntryContent(
		const std::string &id, const std::string &label, const std::filesystem::path &executable
	) {
		if (!std::filesystem::exists(executable)) return {};
		// Once for the quotes around it and once for the file format, where a `%`
		// is a field of its own.
		std::string command;
		for (const char c : executable.string()) {
			if (c == '\\') {
				command += "\\\\\\\\";
			} else if (c == '"' || c == '`' || c == '$') {
				command += "\\\\";
				command += c;
			} else if (c == '%') {
				command += "%%";
			} else {
				command += c;
			}
		}
		std::string content = "[Desktop Entry]\nType=Application\n";
		content += "Name=Atomic " + label + "\n";
		if (const Component *component = Find(id)) content += "Comment=" + component->Blurb + "\n";
		content += "Exec=\"" + command + "\"\n";
		const std::filesystem::path icon = executable.parent_path() / "icon.png";
		if (std::filesystem::exists(icon)) content += "Icon=" + icon.string() + "\n";
		content += std::string("Terminal=") + (HasWindow(id) ? "false" : "true") + "\n";
		content += "Categories=Game;\nX-Atomic-Component=" + id + "\n";
		return content;
	}

	bool InstallDesktopShortcut(
		const std::string &id,
		const std::string &label,
		const std::filesystem::path &executable,
		const std::filesystem::path &applicationsDir,
		std::string &error
	) {
		if (!std::filesystem::exists(executable)) {
			error = "no executable at " + executable.string() + " for shortcut '" + id + "'";
			return false;
		}
		std::error_code ignored;
		std::filesystem::create_directories(applicationsDir, ignored);
		const std::filesystem::path target = ShortcutPath(id, label, applicationsDir);
#if defined(_WIN32)
		const bool written = WriteShellLink(executable, target);
#else
		std::ofstream out(target, std::ios::trunc);
#if defined(__APPLE__)
		std::string quoted;
		for (const char c : executable.string())
			quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
		out << "#!/bin/sh\nexec '" << quoted << "'\n";
		out.close();
		std::filesystem::permissions(
			target, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add, ignored
		);
#else
		out << DesktopEntryContent(id, label, executable);
		out.close();
#endif
		const bool written = static_cast<bool>(out);
#endif
		if (!written) error = "cannot write shortcut " + target.string();
		return written;
	}

	void RemoveDesktopShortcut(const std::string &id, const std::filesystem::path &applicationsDir) {
		const Component *component = Find(id);
		if (component == nullptr) return;
		std::error_code ignored;
		std::filesystem::remove(ShortcutPath(id, component->Label, applicationsDir), ignored);
	}

	bool LaunchDetached(const std::filesystem::path &executable) {
		if (!std::filesystem::exists(executable)) return false;
#if defined(_WIN32)
		STARTUPINFOW info{};
		info.cb = sizeof(info);
		PROCESS_INFORMATION process{};
		// Wide, so an install under a user name outside the ANSI code page starts.
		std::wstring command = L"\"" + executable.wstring() + L"\"";
		return CreateProcessW(
				   executable.c_str(),
				   command.data(),
				   nullptr,
				   nullptr,
				   FALSE,
				   DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
				   nullptr,
				   executable.parent_path().c_str(),
				   &info,
				   &process
			   ) != 0 &&
			   CloseHandle(process.hProcess) && CloseHandle(process.hThread);
#else
		if (access(executable.c_str(), X_OK) != 0) return false;
		// Everything the children need, made while it is safe to allocate.
		const std::string program = executable.string();
		const std::string name = executable.filename().string();
		const std::string folder = executable.parent_path().string();
		// Twice, so that the program belongs to the system and not to the
		// installer, which would have to collect it when it ends.
		const pid_t pid = fork();
		if (pid < 0) return false;
		if (pid == 0) {
			setsid();
			if (fork() != 0) _exit(0);
			if (chdir(folder.c_str()) != 0) _exit(127);
			execl(program.c_str(), name.c_str(), static_cast<char *>(nullptr));
			_exit(127);
		}
		int status = 0;
		waitpid(pid, &status, 0);
		return true;
#endif
	}

	std::filesystem::path DefaultRoot() {
		return HomeDirectory() / "atomic";
	}

	std::filesystem::path DefaultApplicationsDir() {
#if defined(__linux__)
		// arch-waiver environment-read: the desktop's own folder for programs
		if (const char *xdg = std::getenv("XDG_DATA_HOME"))
			return std::filesystem::path(xdg) / "applications";
		return HomeDirectory() / ".local" / "share" / "applications";
#elif defined(_WIN32)
		// Asked for rather than built from the profile folder: OneDrive moves it.
		PWSTR desktop = nullptr;
		std::filesystem::path found = HomeDirectory() / "Desktop";
		if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktop))) found = desktop;
		CoTaskMemFree(desktop);
		return found;
#else
		return HomeDirectory() / "Desktop";
#endif
	}
}

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "InheritedSlot.hpp"

#include <engine/core/Log.hpp>
#include <engine/parallel/Process.hpp>

#include <csignal>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <spawn.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

extern char **environ;

namespace engine::parallel {

	namespace {
		// Reaps a child if it has ended, without waiting when `block` is false.
		ProcessStatus Reap(uint64_t identifier, bool block) {
			ProcessStatus status;
			if (identifier == 0) {
				status.Reason = ExitReason::Gone;
				return status;
			}

			int state = 0;
			const pid_t result = ::waitpid(static_cast<pid_t>(identifier), &state, block ? 0 : WNOHANG);

			if (result == 0) {
				status.Reason = ExitReason::Running;
				return status;
			}
			if (result < 0) {
				// Already reaped, or never ours. Either way there is nothing
				// left to observe.
				status.Reason = ExitReason::Gone;
				return status;
			}

			if (WIFEXITED(state)) {
				status.Reason = ExitReason::Exited;
				status.Code = WEXITSTATUS(state);
			} else if (WIFSIGNALED(state)) {
				// This is what a hard fault looks like from outside: an abort
				// from the affinity check, a segfault, or the OOM killer.
				status.Reason = ExitReason::Signalled;
				status.Signal = WTERMSIG(state);
			} else {
				status.Reason = ExitReason::Gone;
			}

			return status;
		}
	}

	Process::~Process() {
		// A supervisor that goes away must not leave hosts behind: an orphaned
		// host holds its worlds, its memory and its port, and nothing is left
		// that knows to stop it.
		if (Identifier != 0 && Poll().Alive()) {
			Kill();
			Wait();
		}
	}

	Process::Process(Process &&other) noexcept : Identifier(other.Identifier), Last(other.Last) {
		other.Identifier = 0;
		other.Last = ProcessStatus{};
	}

	Process &Process::operator=(Process &&other) noexcept {
		if (this == &other) {
			return *this;
		}

		if (Identifier != 0 && Poll().Alive()) {
			Kill();
			Wait();
		}

		Identifier = other.Identifier;
		Last = other.Last;
		other.Identifier = 0;
		other.Last = ProcessStatus{};
		return *this;
	}

	bool Process::Start(const std::filesystem::path &program, const std::vector<std::string> &arguments) {
		return StartImpl(program, arguments, ChannelEnd{}, nullptr);
	}

	bool Process::Start(
		const std::filesystem::path &program,
		const std::vector<std::string> &arguments,
		const std::filesystem::path &workingDirectory
	) {
		return StartImpl(program, arguments, ChannelEnd{}, &workingDirectory);
	}

	bool Process::Start(
		const std::filesystem::path &program, const std::vector<std::string> &arguments, ChannelEnd endpoint
	) {
		return StartImpl(program, arguments, std::move(endpoint), nullptr);
	}

	bool Process::StartImpl(
		const std::filesystem::path &program,
		const std::vector<std::string> &arguments,
		ChannelEnd endpoint,
		const std::filesystem::path *workingDirectory
	) {
		if (Identifier != 0) {
			return false;
		}

		// posix_spawn rather than fork+exec: a fork from a process that already
		// has a job pool duplicates every thread's view of the heap and is
		// famously unsafe between the fork and the exec. posix_spawn does the
		// whole thing without that window.
		const std::string path = program.string();

		std::vector<std::string> owned;
		owned.reserve(arguments.size() + 1);
		owned.push_back(path);
		owned.insert(owned.end(), arguments.begin(), arguments.end());

		std::vector<char *> argv;
		argv.reserve(owned.size() + 1);
		for (std::string &argument : owned) {
			argv.push_back(argument.data());
		}
		argv.push_back(nullptr);

		posix_spawn_file_actions_t actions;
		posix_spawn_file_actions_t *actionsPointer = nullptr;
		int spare = -1;

		if (endpoint.Valid() || workingDirectory != nullptr) {
			const int initialized = ::posix_spawn_file_actions_init(&actions);
			if (initialized != 0) {
				ENGINE_ERROR(
					"could not prepare child actions for '{}': {}", path, std::strerror(initialized)
				);
				return false;
			}
			actionsPointer = &actions;
		}

		if (endpoint.Valid()) {
			auto handle = static_cast<int>(endpoint.Raw());

			// `dup2(3, 3)` is defined to do nothing at all - including not
			// clearing close-on-exec - so a handle that already landed on the
			// slot has to move before it can be placed there.
			if (handle == INHERITED) {
				spare = ::dup(handle);
				if (spare < 0) {
					ENGINE_ERROR("could not prepare a channel for '{}': {}", path, std::strerror(errno));
					if (actionsPointer != nullptr) {
						::posix_spawn_file_actions_destroy(&actions);
					}
					return false;
				}
				handle = spare;
			}

			// The duplicate lands without close-on-exec, which is what lets it
			// survive the exec while every other handle this process holds -
			// including the driver's own end of this very channel - does not.
			const int duplicated = ::posix_spawn_file_actions_adddup2(&actions, handle, INHERITED);
			if (duplicated != 0) {
				ENGINE_ERROR("could not prepare a channel for '{}': {}", path, std::strerror(duplicated));
				::posix_spawn_file_actions_destroy(&actions);
				if (spare >= 0) {
					::close(spare);
				}
				endpoint.Close();
				return false;
			}
		}

		if (workingDirectory != nullptr) {
			const std::string directory = workingDirectory->string();
			const int changed = ::posix_spawn_file_actions_addchdir_np(&actions, directory.c_str());
			if (changed != 0) {
				ENGINE_ERROR("could not set child directory '{}': {}", directory, std::strerror(changed));
				::posix_spawn_file_actions_destroy(&actions);
				if (spare >= 0) {
					::close(spare);
				}
				endpoint.Close();
				return false;
			}
		}

		pid_t child = 0;
		const int failure =
			::posix_spawn(&child, path.c_str(), actionsPointer, nullptr, argv.data(), environ);

		if (actionsPointer != nullptr) {
			::posix_spawn_file_actions_destroy(actionsPointer);
		}
		if (spare >= 0) {
			::close(spare);
		}

		// Closed here, on both paths. While this process holds a copy the child
		// can never see the channel end, because the kernel counts references
		// rather than intentions.
		endpoint.Close();

		if (failure != 0) {
			ENGINE_ERROR("could not start '{}': {}", path, std::strerror(failure));
			return false;
		}

		Identifier = static_cast<uint64_t>(child);
		Last = ProcessStatus{};
		Last.Reason = ExitReason::Running;
		return true;
	}

	ProcessStatus Process::Poll() {
		if (Identifier == 0) {
			return Last;
		}

		const ProcessStatus status = Reap(Identifier, false);
		if (!status.Alive()) {
			// Reaped, so nothing accumulates for a supervisor polling every
			// barrier. The last status is kept so a caller can still ask how it
			// ended after the fact.
			Last = status;
			Identifier = 0;
		}
		return status;
	}

	ProcessStatus Process::Wait() {
		if (Identifier == 0) {
			return Last;
		}

		Last = Reap(Identifier, true);
		Identifier = 0;
		return Last;
	}

	bool Process::RequestStop() {
		if (Identifier == 0) {
			return false;
		}
		return ::kill(static_cast<pid_t>(Identifier), SIGTERM) == 0;
	}

	bool Process::Kill() {
		if (Identifier == 0) {
			return false;
		}
		return ::kill(static_cast<pid_t>(Identifier), SIGKILL) == 0;
	}

	namespace {
		// The parent `WatchParent` was given, or zero.
		pid_t WatchedParent = 0;
	}

	uint64_t CurrentProcessId() {
		return static_cast<uint64_t>(::getpid());
	}

	bool WatchParent(uint64_t parent) {
		WatchedParent = static_cast<pid_t>(parent);
#if defined(__linux__)
		// Sent when the thread that spawned this process ends, which for the
		// callers here is the parent's main thread, so its exit or crash.
		(void)::prctl(PR_SET_PDEATHSIG, SIGTERM);
#endif
		// Checked after asking, because a parent that died before the request
		// was made sends nothing.
		return !ParentGone();
	}

	bool ParentGone() {
		// An orphan is adopted by init or a subreaper, so its parent id
		// changes the moment the original one ends.
		return WatchedParent != 0 && ::getppid() != WatchedParent;
	}

	uint64_t PeakResidentBytes() {
		rusage usage{};
		if (getrusage(RUSAGE_SELF, &usage) != 0) return 0;
		// Darwin reports bytes, every other POSIX platform kibibytes.
#if defined(__APPLE__)
		return static_cast<uint64_t>(usage.ru_maxrss);
#else
		return static_cast<uint64_t>(usage.ru_maxrss) * 1024u;
#endif
	}

	uint64_t ResidentBytes() {
#if defined(__linux__)
		// The second field of statm is resident pages.
		std::FILE *file = std::fopen("/proc/self/statm", "r");
		if (file == nullptr) return 0;
		unsigned long long size = 0;
		unsigned long long resident = 0;
		const int read = std::fscanf(file, "%llu %llu", &size, &resident);
		std::fclose(file);
		if (read != 2) return 0;
		return static_cast<uint64_t>(resident) * static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
#else
		return 0;
#endif
	}

	ResidentKinds ReadResidentKinds() {
		ResidentKinds kinds;
#if defined(__linux__)
		std::FILE *file = std::fopen("/proc/self/status", "r");
		if (file == nullptr) return kinds;
		char line[256];
		unsigned long long kibibytes = 0;
		while (std::fgets(line, sizeof(line), file) != nullptr) {
			if (std::sscanf(line, "RssFile: %llu", &kibibytes) == 1) kinds.FileBytes = kibibytes * 1024u;
			if (std::sscanf(line, "RssShmem: %llu", &kibibytes) == 1) kinds.SharedBytes = kibibytes * 1024u;
		}
		std::fclose(file);
#endif
		return kinds;
	}

	void ReturnFreeMemory() {
#if defined(__GLIBC__)
		(void)malloc_trim(0);
#endif
	}
}

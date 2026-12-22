#include <engine/core/Log.hpp>
#include <engine/parallel/FileLock.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/world/CellSpill.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace engine::world {

	namespace {
		namespace fs = std::filesystem;
		using Clock = std::chrono::steady_clock;
		using Bytes = std::vector<std::byte>;

		constexpr std::string_view DIRECTORY_PREFIX = "atomic-cell-spill-";
		constexpr const char *LOCK_NAME = "atomic-cell-spill.lock";
		constexpr const char *CELL_EXTENSION = ".cell";
		// How long nothing is put away after a write failed.
		constexpr std::chrono::seconds RETRY{30};
		// Bytes that may wait for the disk. Past this `Put` waits with them, so a
		// slow disk costs time and not memory.
		constexpr uint64_t MAXIMUM_WAITING = 256ull * 1024 * 1024;

		// Where one machine keeps large files that need not last. `/tmp` is often
		// memory, which would free nothing.
		fs::path RootOf(const fs::path &root) {
			if (!root.empty()) return root;
			std::error_code ignored;
			if (const fs::path kept = "/var/tmp"; fs::is_directory(kept, ignored)) return kept;
			const fs::path temporary = fs::temp_directory_path(ignored);
			return ignored ? fs::path{} : temporary;
		}

		// Counted by every file, which may outlive the directory's owner by one
		// task.
		struct Counters {
			std::atomic<uint64_t> Cells{0};
			std::atomic<uint64_t> Bytes{0};
			std::atomic<uint64_t> Waiting{0};
			std::atomic<uint64_t> Failures{0};
			std::atomic<Clock::rep> FailedAt{0};
		};

		// One cell's file and its bytes while they are in memory. Shared with the
		// task writing or reading it, which holds no more than this.
		struct CellFile {
			std::shared_ptr<Counters> Counted;
			fs::path Path;
			size_t Size = 0;

			mutable std::mutex Guard;
			std::shared_ptr<const Bytes> Memory;
			bool Written = false;
			bool Failed = false;
			bool Reading = false;
			bool Wanted = false;

			~CellFile() {
				std::error_code ignored;
				fs::remove(Path, ignored);
				Counted->Cells--;
				Counted->Bytes -= Size;
			}

			void Write() {
				std::shared_ptr<const Bytes> bytes;
				{
					const std::scoped_lock hold(Guard);
					bytes = Memory;
				}
				std::ofstream file(Path, std::ios::binary | std::ios::trunc);
				file.write(
					reinterpret_cast<const char *>(bytes->data()), static_cast<std::streamsize>(bytes->size())
				);
				file.close();
				const bool written = file.good();
				Counted->Waiting -= Size;
				if (!written) {
					Counted->Failures++;
					Counted->FailedAt = Clock::now().time_since_epoch().count();
				}
				const std::scoped_lock hold(Guard);
				Written = written;
				Failed = !written;
				if (written && !Wanted) Memory.reset();
			}

			std::shared_ptr<const Bytes> Load() const {
				std::ifstream file(Path, std::ios::binary);
				auto bytes = std::make_shared<Bytes>(Size);
				file.read(reinterpret_cast<char *>(bytes->data()), static_cast<std::streamsize>(Size));
				// One byte more means it is not the file that was written.
				if (!file || file.peek() != std::ifstream::traits_type::eof()) return nullptr;
				return bytes;
			}

			void Fill() {
				std::shared_ptr<const Bytes> bytes = Load();
				const std::scoped_lock hold(Guard);
				Reading = false;
				if (Wanted) Memory = std::move(bytes);
			}
		};

		// A run's own directory. Gone with it, with every file in it.
		struct RunDirectory {
			fs::path Path;
			std::optional<parallel::FileLock> Lock;

			RunDirectory() = default;
			RunDirectory(const RunDirectory &) = delete;
			RunDirectory &operator=(const RunDirectory &) = delete;
			~RunDirectory() {
				if (Lock) (void)Remove(Path, std::move(*Lock));
			}

			bool Make(const fs::path &root) {
				std::random_device chance;
				for (int attempt = 0; attempt < 16; attempt++) {
					const fs::path path =
						root / (std::string(DIRECTORY_PREFIX) + std::to_string(parallel::CurrentProcessId()) +
								'-' + std::to_string(chance()));
					std::error_code failure;
					if (!fs::create_directory(path, failure)) {
						if (failure) return false;
						continue;
					}
					fs::permissions(path, fs::perms::owner_all, failure);
					// Nobody else can have it, unless another run took the new
					// directory for a leftover in between.
					if ((Lock = parallel::FileLock::Take(path / LOCK_NAME))) {
						Path = path;
						return true;
					}
				}
				return false;
			}

			// Deletes a directory whose lock is held here.
			static bool Remove(const fs::path &path, parallel::FileLock lock) {
				std::error_code failure;
				std::vector<fs::path> files;
				for (fs::directory_iterator at(path, failure), last; !failure && at != last;
					 at.increment(failure)) {
					const fs::path name = at->path().filename();
					if (name == LOCK_NAME) continue;
					// Not ours, so neither is the decision to delete it.
					if (name.extension() != CELL_EXTENSION ||
						at->symlink_status(failure).type() != fs::file_type::regular)
						return false;
					files.push_back(at->path());
				}
				if (failure) return false;
				for (const fs::path &file : files)
					fs::remove(file, failure);
				// Windows does not delete a file that is open.
				{ const parallel::FileLock done = std::move(lock); }
				fs::remove(path / LOCK_NAME, failure);
				return fs::remove(path, failure) && !failure;
			}
		};
	}

	struct CellSpill::Area {
		CellSpillSettings Settings;
		std::shared_ptr<Counters> Counted = std::make_shared<Counters>();
		RunDirectory Directory;
		uint64_t Next = 0;
		// What the last cell refused for its size needed, or zero.
		uint64_t Refused = 0;
		bool Warned = false;
		// Last, so its tasks end before the directory goes.
		parallel::TaskScope Work{"world.cell-spill", parallel::TaskLane::Background};

		bool Cooling() const {
			const Clock::rep failed = Counted->FailedAt;
			return failed != 0 && Clock::now() - Clock::time_point(Clock::duration(failed)) < RETRY;
		}

		void Warn(std::string_view why) {
			if (!std::exchange(Warned, true))
				ENGINE_WARN("streaming: {}; cells nobody is near stay loaded until that changes", why);
		}
	};

	struct CellSpill::Cell final : SpilledCell {
		std::shared_ptr<Area> Home;
		std::shared_ptr<CellFile> File;

		~Cell() override {
			// Deleting is the disk's work too.
			Home->Work.Start("world.cell-spill.drop", [file = std::move(File)]() mutable { file.reset(); });
		}
		size_t Size() const override {
			return File->Size;
		}
		bool Failed() const override {
			const std::scoped_lock hold(File->Guard);
			return File->Failed;
		}
		void ReadAhead() override {
			const std::scoped_lock hold(File->Guard);
			File->Wanted = true;
			if (File->Memory != nullptr || File->Reading || File->Failed) return;
			File->Reading = true;
			Home->Work.Start("world.cell-spill.read", [file = File] { file->Fill(); });
		}
		void Cool() override {
			const std::scoped_lock hold(File->Guard);
			File->Wanted = false;
			if (File->Written) File->Memory.reset();
		}
		bool Read(std::vector<std::byte> &out) const override {
			std::shared_ptr<const Bytes> bytes;
			{
				const std::scoped_lock hold(File->Guard);
				bytes = File->Memory;
			}
			if (bytes == nullptr) bytes = File->Load();
			if (bytes == nullptr) return false;
			out = *bytes;
			return true;
		}
	};

	uint64_t CellSpillBytes(int64_t mebibytes) {
		constexpr int64_t MOST = int64_t{1} << 30;
		return static_cast<uint64_t>(std::clamp<int64_t>(mebibytes, 0, MOST)) << 20;
	}

	CellSpill::CellSpill(CellSpillSettings settings) : Held(std::make_shared<Area>()) {
		Held->Settings = std::move(settings);
		static std::mutex guard;
		static std::set<fs::path> wiped;
		const fs::path root = RootOf(Held->Settings.Root);
		const std::scoped_lock hold(guard);
		if (wiped.insert(root).second) (void)WipeLeftovers(root);
	}

	CellSpill::~CellSpill() = default;

	bool CellSpill::Accepts() const {
		const uint64_t held = Held->Counted->Bytes;
		return !Held->Cooling() && held < Held->Settings.MaximumBytes &&
			   (Held->Refused == 0 || Held->Refused <= Held->Settings.MaximumBytes - held);
	}

	std::shared_ptr<SpilledCell> CellSpill::Put(std::vector<std::byte> &bytes) {
		Area &area = *Held;
		const uint64_t size = bytes.size();
		const uint64_t held = area.Counted->Bytes;
		if (size > area.Settings.MaximumBytes || held > area.Settings.MaximumBytes - size) {
			area.Refused = size;
			area.Warn("the space for cells on the disk is used up");
			return nullptr;
		}
		area.Refused = 0;
		if (!area.Directory.Lock && !area.Directory.Make(RootOf(area.Settings.Root))) {
			area.Counted->FailedAt = Clock::now().time_since_epoch().count();
			area.Counted->Failures++;
			area.Warn("there is no place on the disk for cells");
			return nullptr;
		}
		if (area.Counted->Waiting > MAXIMUM_WAITING) area.Work.Join();

		auto file = std::make_shared<CellFile>();
		file->Counted = area.Counted;
		file->Path = area.Directory.Path / (std::to_string(area.Next++) + CELL_EXTENSION);
		file->Size = bytes.size();
		file->Memory = std::make_shared<const Bytes>(std::move(bytes));
		area.Counted->Cells++;
		area.Counted->Bytes += size;
		area.Counted->Waiting += size;
		area.Work.Start("world.cell-spill.write", [file] { file->Write(); });
		auto cell = std::make_shared<Cell>();
		cell->Home = Held;
		cell->File = std::move(file);
		return cell;
	}

	void CellSpill::Poll() {
		Held->Work.Poll();
	}

	CellSpillStatistics CellSpill::Statistics() const {
		const Counters &counted = *Held->Counted;
		return {counted.Cells, counted.Bytes, counted.Failures};
	}

	std::filesystem::path CellSpill::Directory() const {
		return Held->Directory.Path;
	}

	size_t CellSpill::WipeLeftovers(const std::filesystem::path &root) {
		std::error_code failure;
		std::vector<fs::path> found;
		for (fs::directory_iterator at(RootOf(root), failure), last; !failure && at != last;
			 at.increment(failure)) {
			std::error_code ignored;
			if (at->path().filename().string().starts_with(DIRECTORY_PREFIX) &&
				at->symlink_status(ignored).type() == fs::file_type::directory)
				found.push_back(at->path());
		}
		size_t gone = 0;
		for (const fs::path &path : found)
			if (auto lock = parallel::FileLock::TakeExisting(path / LOCK_NAME))
				gone += RunDirectory::Remove(path, std::move(*lock)) ? 1 : 0;
		if (gone != 0) ENGINE_INFO("streaming: deleted the cells of {} run(s) that did not end", gone);
		return gone;
	}
}

#include <engine/assets/Texture.hpp>
#include <engine/audio/Mp3.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Video.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/scene/Audio.hpp>
#include <engine/video/Decoder.hpp>

#include <algorithm>
#include <atomic>
#include <client/Videos.hpp>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>

namespace client {
	namespace {
		using engine::audio::Command;
		using engine::audio::CommandKind;
		using engine::audio::NodeKind;

		// Pictures the worker decodes for one video before it lets the next one
		// have a turn.
		constexpr uint32_t WORKER_BUDGET = 16;

		// How long an element may go undrawn before its picture and decoder are
		// released, in seconds. Long enough that a menu flicked shut and open
		// again decodes nothing twice.
		constexpr double UNDRAWN_SECONDS = 1.0;

		// A start is this fraction of a second ahead of the mixer's clock, for
		// the reason `SoundStage` schedules its own.
		constexpr uint32_t VIDEO_START_DELAY_DIVISOR = 20;

		// Below this a gain is not worth a command.
		constexpr float VIDEO_GAIN_EPSILON = 1.0f / 4096.0f;

		// The device publishes its clock a block at a time, so a difference
		// smaller than two blocks says nothing.
		constexpr double DRIFT_IGNORED = 0.025;

		// Past this the voice is moved, because leaning would take seconds.
		constexpr double DRIFT_MAXIMUM = 0.25;

		// How much faster or slower than real time the picture may run while it
		// catches up with the sound.
		constexpr double DRIFT_LEAN = 0.1;

		// The shortest time between two moves of one voice for drift.
		constexpr double RESEAT_SECONDS = 1.0;

		// A device whose clock stands still this long is not playing, and
		// nothing follows it.
		constexpr double CLOCK_STALLED_SECONDS = 0.2;

		// Commands that build a voice and start it: two nodes, two wires, the
		// samples, the gain, the position and the start.
		constexpr size_t OPEN_COMMANDS = 8;

		// No picture handed out yet.
		constexpr uint32_t NO_FRAME = std::numeric_limits<uint32_t>::max();
	}

	// One request, its pixels, and the decoder that fills them.
	//
	// Whoever `Phase` names owns everything but `Cancelled`: the worker while
	// `Working`, the stage otherwise.
	struct VideoPicture {
		enum class Step : uint8_t {
			Idle,
			Working,
			Ready,
		};

		explicit VideoPicture(std::shared_ptr<const engine::video::VideoClip> clip)
			: Clip(std::move(clip)), Decoder(Clip) {
			Pixels.resize(size_t{Clip->Info().Width} * Clip->Info().Height * 4);
		}

		// Decodes towards `Frame`.
		//
		// @return Whether the picture is done.
		bool Work(uint32_t budget) {
			if (Decoder.Decode(Frame, budget) == engine::video::DecodeStatus::Partial) {
				return false;
			}
			(void)Decoder.CopyRgba(Pixels);
			Phase.store(Step::Ready, std::memory_order_release);
			return true;
		}

		std::shared_ptr<const engine::video::VideoClip> Clip;
		engine::video::VideoDecoder Decoder;
		std::vector<std::byte> Pixels;
		uint32_t Frame = 0;
		std::atomic<Step> Phase{Step::Idle};

		// Set by the stage when nobody wants the picture any more.
		std::atomic<bool> Cancelled{false};
	};

	namespace {
		// One thread and the tasks waiting for it.
		class Lane {
		  public:
			// Does some of the work and answers whether it is finished. An
			// unfinished one goes to the end of the queue.
			using Task = std::function<bool()>;

			~Lane() {
				{
					const std::lock_guard lock(Gate);
					Stopping = true;
				}
				Wake.notify_all();
				if (Thread.joinable()) {
					Thread.join();
				}
			}

			void Post(Task task) {
				{
					const std::lock_guard lock(Gate);
					Queue.push_back(std::move(task));
				}
				if (!Thread.joinable()) {
					Thread = std::thread([this] { Run(); });
				}
				Wake.notify_one();
			}

		  private:
			void Run() {
				std::unique_lock lock(Gate);
				while (true) {
					Wake.wait(lock, [this] { return Stopping || !Queue.empty(); });
					if (Stopping) {
						return;
					}
					Task task = std::move(Queue.front());
					Queue.pop_front();
					lock.unlock();

					const bool done = task();

					// What a finished task held can be large, and freeing it is
					// not something to do under the lock.
					if (done) {
						task = nullptr;
					}
					lock.lock();
					if (!done) {
						Queue.push_back(std::move(task));
					}
				}
			}

			std::mutex Gate;
			std::condition_variable Wake;
			std::deque<Task> Queue;
			bool Stopping = false;
			std::thread Thread;
		};
	}

	struct VideoWorker::State {
		std::mutex Gate;
		std::vector<OpenedVideo> Opened;

		// Last, so both threads have stopped before what they write to goes.
		Lane Files;
		Lane Pictures;
	};

	VideoWorker::VideoWorker() : Data(std::make_unique<State>()) {}

	VideoWorker::~VideoWorker() = default;

	void VideoWorker::Submit(std::shared_ptr<VideoPicture> picture) {
		Data->Pictures.Post([picture = std::move(picture)] {
			if (picture->Cancelled.load(std::memory_order_relaxed)) {
				return true;
			}
			ENGINE_PROFILE_CAT("client::VideoWorker picture", engine::core::ProfileCategory::Engine);
			return picture->Work(WORKER_BUDGET);
		});
	}

	namespace {
		// Opens one file into what the catalogue takes.
		OpenedVideo OpenFile(
			engine::core::Name name,
			engine::video::VideoFile file,
			size_t fileBytes,
			const engine::audio::AudioFormat &format
		) {
			OpenedVideo opened;
			opened.Name = name;
			opened.Video = OpenVideo(std::move(file), format, opened.Failure);
			if (opened.Video.has_value()) {
				opened.Video->FileBytes = fileBytes;
			}
			return opened;
		}

		// A file held in memory, for content that came with no cache to read it
		// back from.
		engine::video::VideoFile MemoryFile(std::vector<std::byte> bytes) {
			engine::video::VideoFile file{.Bytes = bytes.size(), .Read = {}};
			file.Read = [held = std::make_shared<const std::vector<std::byte>>(std::move(bytes))](
							uint64_t offset, std::span<std::byte> into
						) {
				if (offset > held->size() || into.size() > held->size() - offset) {
					return false;
				}
				std::copy_n(held->begin() + static_cast<ptrdiff_t>(offset), into.size(), into.begin());
				return true;
			};
			return file;
		}

		// A file staged beside the program. Empty when it cannot be opened.
		engine::video::VideoFile DiskFile(const std::filesystem::path &path) {
			struct Opened {
				std::mutex Gate;
				std::ifstream Input;
			};
			auto held = std::make_shared<Opened>();
			held->Input.open(path, std::ios::binary | std::ios::ate);
			const std::streamoff size = held->Input ? std::streamoff(held->Input.tellg()) : 0;
			return {
				.Bytes = static_cast<uint64_t>(std::max<std::streamoff>(size, 0)),
				.Read = [held = std::move(held)](uint64_t offset, std::span<std::byte> into) {
					const std::lock_guard lock(held->Gate);
					held->Input.clear();
					held->Input.seekg(static_cast<std::streamoff>(offset));
					held->Input.read(
						reinterpret_cast<char *>(into.data()), static_cast<std::streamsize>(into.size())
					);
					return static_cast<bool>(held->Input);
				},
			};
		}
	}

	void VideoWorker::Open(
		engine::core::Name name,
		engine::video::VideoFile file,
		size_t fileBytes,
		const engine::audio::AudioFormat &format
	) {
		Data->Files.Post([state = Data.get(), name, file = std::move(file), fileBytes, format] {
			ENGINE_PROFILE_CAT("client::VideoWorker file", engine::core::ProfileCategory::Assets);
			OpenedVideo opened = OpenFile(name, file, fileBytes, format);
			const std::lock_guard lock(state->Gate);
			state->Opened.push_back(std::move(opened));
			return true;
		});
	}

	std::vector<OpenedVideo> VideoWorker::TakeOpened() {
		const std::lock_guard lock(Data->Gate);
		return std::exchange(Data->Opened, {});
	}

	std::optional<LoadedVideo> OpenVideo(
		std::span<const std::byte> bytes, const engine::audio::AudioFormat &format, std::string &failure
	) {
		auto opened = OpenVideo(MemoryFile({bytes.begin(), bytes.end()}), format, failure);
		if (opened.has_value()) {
			opened->FileBytes = bytes.size();
		}
		return opened;
	}

	std::optional<LoadedVideo>
	OpenVideo(engine::video::VideoFile file, const engine::audio::AudioFormat &format, std::string &failure) {
		LoadedVideo video;
		video.Clip = engine::video::VideoClip::Open(std::move(file), failure);
		if (video.Clip == nullptr) {
			return std::nullopt;
		}

		if (video.Clip->AudioBytes() == 0) {
			return video;
		}
		const std::vector<std::byte> track = video.Clip->ReadAudio();
		const std::optional<engine::audio::SampleBuffer> decoded = engine::audio::DecodeMp3(track);
		if (!decoded.has_value() || decoded->Empty()) {
			ENGINE_WARN("video: the sound track does not decode, so it plays silent");
			return video;
		}
		engine::audio::SampleBuffer converted = decoded->ConvertTo(format);
		if (!converted.Empty()) {
			video.Sound = std::make_shared<const engine::audio::SampleBuffer>(std::move(converted));
		}
		return video;
	}

	size_t LoadedVideo::HeldBytes() const {
		return FileBytes + (Sound == nullptr ? 0 : Sound->Data().size_bytes());
	}

	bool VideoCatalogue::Add(engine::core::Name name, LoadedVideo video) {
		if (!name.IsValid() || video.Clip == nullptr) {
			return false;
		}
		ByName[name.Id()] = Entry{.Name = name, .Video = std::move(video)};
		return true;
	}

	std::vector<engine::core::Name> VideoCatalogue::ReleaseUnused() {
		std::vector<engine::core::Name> dropped;
		std::erase_if(ByName, [&](const auto &entry) {
			if (entry.second.Video.Clip.use_count() > 1) {
				return false;
			}
			dropped.push_back(entry.second.Name);
			return true;
		});
		return dropped;
	}

	size_t VideoCatalogue::HeldBytes() const {
		size_t total = 0;
		for (const auto &[id, entry] : ByName) {
			total += entry.Video.HeldBytes();
		}
		return total;
	}

	const LoadedVideo *VideoCatalogue::Find(engine::core::Name name) const {
		const auto found = ByName.find(name.Id());
		return found == ByName.end() ? nullptr : &found->second.Video;
	}

	void VideoLibrary::IndexPackaged() {
		Packaged.clear();
		std::error_code error;
		std::filesystem::path directory = engine::core::Paths::Assets() / "video";
		if (!std::filesystem::is_directory(directory, error)) {
			directory = engine::core::Paths::Base().parent_path() / "assets" / "video";
			if (!std::filesystem::is_directory(directory, error)) {
				return;
			}
		}
		for (std::filesystem::directory_iterator entries(directory, error), end; entries != end && !error;
			 entries.increment(error)) {
			if (entries->path().extension() != ".mpg") {
				continue;
			}
			const engine::core::Name name("video/" + entries->path().filename().generic_string());
			Packaged.emplace(name.Id(), PackagedFile{.Path = entries->path()});
		}
		if (error) {
			ENGINE_WARN("video: cannot list packaged videos in {}", directory.string());
		}
	}

	void VideoLibrary::Open(
		engine::core::Name name, std::vector<std::byte> bytes, const engine::audio::AudioFormat &format
	) {
		const size_t held = bytes.size();
		Open(name, MemoryFile(std::move(bytes)), held, format);
	}

	void VideoLibrary::Open(
		engine::core::Name name, engine::video::VideoFile file, const engine::audio::AudioFormat &format
	) {
		Open(name, std::move(file), 0, format);
	}

	void VideoLibrary::Open(
		engine::core::Name name,
		engine::video::VideoFile file,
		size_t fileBytes,
		const engine::audio::AudioFormat &format
	) {
		if (!Inline) {
			Decoding.Open(name, std::move(file), fileBytes, format);
			return;
		}
		Add(OpenFile(name, std::move(file), fileBytes, format));
	}

	void VideoLibrary::OpenNamed(engine::ecs::Store &store, const engine::audio::AudioFormat &format) {
		if (Packaged.empty()) {
			return;
		}
		store.Each<const engine::gui::VideoSource>([&](engine::ecs::Entity,
													   const engine::gui::VideoSource &source) {
			const auto pending = Packaged.find(source.Video.Id());
			if (pending == Packaged.end() || pending->second.Opened) {
				return;
			}
			pending->second.Opened = true;

			engine::video::VideoFile file = DiskFile(pending->second.Path);
			if (file.Bytes == 0) {
				ENGINE_WARN("video: cannot read packaged video {}", pending->second.Path.string());
				return;
			}
			Open(source.Video, std::move(file), format);
		});
	}

	std::vector<engine::core::Name> VideoLibrary::TakeReleased() {
		return std::exchange(Released, {});
	}

	void VideoLibrary::Pump() {
		for (OpenedVideo &opened : Decoding.TakeOpened()) {
			Add(std::move(opened));
		}
	}

	void VideoLibrary::Add(OpenedVideo opened) {
		if (!opened.Video.has_value()) {
			ENGINE_WARN("video: {} does not play: {}", opened.Name.Text(), opened.Failure);
			return;
		}
		if (Opened.Count() >= MAXIMUM_OPEN_VIDEOS ||
			Opened.HeldBytes() + opened.Video->HeldBytes() > MAXIMUM_VIDEO_HELD_BYTES) {
			for (const engine::core::Name name : Opened.ReleaseUnused()) {
				if (const auto packaged = Packaged.find(name.Id()); packaged != Packaged.end()) {
					packaged->second.Opened = false;
				} else {
					Released.push_back(name);
				}
			}
		}
		if (Opened.Count() >= MAXIMUM_OPEN_VIDEOS) {
			ENGINE_WARN("video: {} does not play: {} are already open", opened.Name.Text(), Opened.Count());
			return;
		}
		if (Opened.HeldBytes() + opened.Video->HeldBytes() > MAXIMUM_VIDEO_HELD_BYTES) {
			ENGINE_WARN(
				"video: {} plays silent, the open videos already hold {} MiB",
				opened.Name.Text(),
				Opened.HeldBytes() / (1024 * 1024)
			);
			opened.Video->Sound.reset();
		}
		if (Opened.HeldBytes() + opened.Video->HeldBytes() > MAXIMUM_VIDEO_HELD_BYTES) {
			ENGINE_WARN("video: {} does not play: no memory left for it", opened.Name.Text());
			return;
		}
		const engine::video::VideoInfo &info = opened.Video->Clip->Info();
		ENGINE_INFO(
			"video: {} opened ({:.1f}s, {}x{} at {:.2f} fps, {})",
			opened.Name.Text(),
			info.DurationSeconds,
			info.Width,
			info.Height,
			info.FramesPerSecond,
			opened.Video->Sound ? "with sound" : "silent"
		);
		(void)Opened.Add(opened.Name, std::move(*opened.Video));
	}

	// A player node into a fader into the output.
	struct VideoStage::Voice {
		engine::audio::NodeId Player;
		engine::audio::NodeId Fader;

		// The gain last posted.
		float Level = 1.0f;

		// The place in the video heard at a moment of the mixer's clock. The
		// two move together from there.
		//@{
		uint64_t AtSample = 0;
		double AtSeconds = 0.0;
		//@}
	};

	struct VideoStage::Player {
		engine::core::Name Video;
		LoadedVideo Loaded;

		double Position = 0.0;
		double Length = 0.0;

		// `VideoPlayback::Seeks` as last acted on.
		uint32_t Seeks = 0;

		// `VideoPlaying::Playing` as last acted on.
		bool Playing = false;

		// Whether the clock moved this frame.
		bool Running = false;

		// Standing on the last picture of a video that does not loop.
		bool Finished = false;

		// The position jumped, so the voice has to follow.
		bool Jumped = false;

		// Seconds since the element was last drawn.
		double Undrawn = 0.0;

		float Volume = 1.0f;

		// How far the sound is ahead of the picture.
		double Drift = 0.0;

		// Seconds since the voice was last moved.
		double SinceReseat = 0.0;

		std::optional<Voice> Sound;

		engine::core::Name Texture;
		std::shared_ptr<VideoPicture> Picture;
		uint32_t ShownFrame = NO_FRAME;

		// The `VideoStage::Pass` that last saw the element.
		uint64_t SeenPass = 0;
	};

	VideoStage::VideoStage(VideoWorker *worker) : Worker(worker) {}

	VideoStage::~VideoStage() {
		for (auto &[entity, player] : Players) {
			if (player->Picture != nullptr) {
				player->Picture->Cancelled.store(true, std::memory_order_relaxed);
			}
		}
	}

	VideoStage::VideoStage(VideoStage &&) noexcept = default;

	VideoStage &VideoStage::operator=(VideoStage &&) noexcept = default;

	void VideoStage::ReleasePicture(Player &player) {
		if (player.Picture != nullptr) {
			player.Picture->Cancelled.store(true, std::memory_order_relaxed);
			player.Picture.reset();
		}
		if (player.ShownFrame != NO_FRAME) {
			Dropped.push_back(player.Texture);
			player.ShownFrame = NO_FRAME;
		}
	}

	void VideoStage::ReleaseVoice(Player &player) {
		if (player.Sound.has_value()) {
			Closing.push_back(*player.Sound);
			player.Sound.reset();
		}
	}

	void VideoStage::Advance(
		engine::ecs::Store &store, const VideoCatalogue &catalogue, double seconds, VideoAuthority authority
	) {
		ENGINE_PROFILE_CAT("client::VideoStage::Advance", engine::core::ProfileCategory::Engine);

		seconds = std::isfinite(seconds) ? std::max(seconds, 0.0) : 0.0;
		++Pass;

		// Collected first, because what follows writes to the store.
		Found.clear();
		store.Each<const engine::gui::VideoSource>(
			[&](engine::ecs::Entity instance, const engine::gui::VideoSource &) { Found.push_back(instance); }
		);
		for (const engine::ecs::Entity instance : Found) {
			AdvanceOne(store, instance, catalogue, seconds, authority);
		}

		for (auto entry = Players.begin(); entry != Players.end();) {
			if (entry->second->SeenPass == Pass) {
				++entry;
				continue;
			}
			ReleasePicture(*entry->second);
			ReleaseVoice(*entry->second);
			entry = Players.erase(entry);
		}
	}

	void VideoStage::AdvanceOne(
		engine::ecs::Store &store,
		engine::ecs::Entity instance,
		const VideoCatalogue &catalogue,
		double seconds,
		VideoAuthority authority
	) {
		const bool running = authority == VideoAuthority::Run;
		const auto *source = store.Get<engine::gui::VideoSource>(instance);
		const auto *wanted = store.Get<engine::gui::VideoPlaying>(instance);
		const auto *playback = store.Get<engine::gui::VideoPlayback>(instance);
		if (source == nullptr || playback == nullptr) {
			return;
		}
		const engine::gui::VideoPlayback before = *playback;
		const engine::core::Name video = source->Video;
		const bool looped = source->Looped;

		auto &slot = Players[instance.Id];
		if (slot == nullptr) {
			slot = std::make_unique<Player>();
			slot->Video = video;
			slot->Texture = engine::gui::VideoTextureName(instance);
			slot->Position = before.TimePosition;
			slot->Seeks = before.Seeks;
		}
		Player &player = *slot;
		player.SeenPass = Pass;
		player.Volume = source->Volume;

		const auto report = [&](engine::gui::VideoEventKind kind) {
			if (running) {
				engine::gui::ReportVideo(store, instance, kind, video);
			}
		};
		const auto jump = [&](double position) {
			player.Position = position;
			player.Finished = false;
			player.Jumped = true;
		};

		if (video != player.Video) {
			player.Video = video;
			player.Loaded = {};
			player.Length = 0.0;
			ReleasePicture(player);
			ReleaseVoice(player);
			jump(0.0);
		}
		if (before.Seeks != player.Seeks) {
			player.Seeks = before.Seeks;
			jump(before.TimePosition);
		}

		const LoadedVideo *arrived = video.IsValid() ? catalogue.Find(video) : nullptr;
		if (arrived != nullptr && arrived->Clip != player.Loaded.Clip) {
			ReleasePicture(player);
			ReleaseVoice(player);
			player.Loaded = *arrived;
			player.Length = arrived->Clip->Info().DurationSeconds;
			player.Jumped = true;
			report(engine::gui::VideoEventKind::Loaded);
		}
		const bool loaded = player.Loaded.Clip != nullptr;

		// A position asked for before the length was known, or past it.
		player.Position = std::max(player.Position, 0.0);
		if (loaded) {
			player.Position = std::min(player.Position, player.Length);
		}

		const bool playing = wanted != nullptr && wanted->Playing;
		if (playing != player.Playing) {
			player.Playing = playing;
			report(playing ? engine::gui::VideoEventKind::Played : engine::gui::VideoEventKind::Paused);
			if (playing && loaded && player.Position >= player.Length) {
				jump(0.0);
			}
		}

		const auto *resolved = store.Get<engine::gui::Resolved>(instance);
		const bool drawn = resolved != nullptr && resolved->Rendered;
		player.Undrawn = drawn ? 0.0 : player.Undrawn + seconds;

		const bool moves = playing && loaded && drawn && !player.Finished;
		if (moves) {
			// A clock that only now starts has not been running for the last
			// frame, so the first frame shows the position it starts from.
			if (player.Running) {
				player.Position +=
					seconds + std::clamp(player.Drift, -DRIFT_LEAN * seconds, DRIFT_LEAN * seconds);
			} else {
				player.Jumped = true;
			}
			if (player.Position >= player.Length) {
				if (looped) {
					jump(std::fmod(player.Position, player.Length));
					report(engine::gui::VideoEventKind::DidLoop);
				} else {
					player.Position = player.Length;
					player.Finished = true;
					if (running) {
						player.Playing = false;
						store.Set(instance, engine::gui::VideoPlaying{});
						report(engine::gui::VideoEventKind::Ended);
					}
				}
			}
		}
		player.Running = moves && !player.Finished;

		engine::gui::VideoPlayback after = before;
		after.TimePosition = player.Position;
		after.TimeLength = player.Length;
		after.IsLoaded = loaded;
		after.Resolution =
			loaded ? engine::core::Vector2{
						 static_cast<float>(player.Loaded.Clip->Info().Width),
						 static_cast<float>(player.Loaded.Clip->Info().Height)
					 }
				   : engine::core::Vector2{};
		if (after.TimePosition != before.TimePosition || after.TimeLength != before.TimeLength ||
			after.IsLoaded != before.IsLoaded || after.Resolution.X != before.Resolution.X ||
			after.Resolution.Y != before.Resolution.Y) {
			store.Set(instance, after);
		}

		if (drawn && loaded) {
			RequestPicture(player);
		} else if (player.Undrawn > UNDRAWN_SECONDS) {
			ReleasePicture(player);
		}
	}

	void VideoStage::RequestPicture(Player &player) {
		const uint32_t due = player.Loaded.Clip->FrameAt(player.Position);
		if (due == player.ShownFrame) {
			return;
		}
		if (player.Picture == nullptr) {
			const auto pixels = [](const engine::video::VideoInfo &info) {
				return size_t{info.Width} * info.Height;
			};
			size_t live = pixels(player.Loaded.Clip->Info());
			for (const auto &[entity, other] : Players) {
				live += other->Picture == nullptr ? 0 : pixels(other->Picture->Clip->Info());
			}
			if (live > MAXIMUM_VIDEO_LIVE_PIXELS) {
				ENGINE_WARN_EVERY(5.0, "video: too many videos on screen, some stay blank");
				return;
			}
			player.Picture = std::make_shared<VideoPicture>(player.Loaded.Clip);
		}

		// One picture at a time. Those that fall due while the decoder is busy,
		// or while nobody takes the last one, are never asked for.
		if (player.Picture->Phase.load(std::memory_order_acquire) != VideoPicture::Step::Idle) {
			return;
		}
		player.Picture->Frame = due;
		player.Picture->Phase.store(VideoPicture::Step::Working, std::memory_order_relaxed);
		if (Worker != nullptr) {
			Worker->Submit(player.Picture);
		} else {
			(void)player.Picture->Work(std::numeric_limits<uint32_t>::max());
		}
	}

	size_t
	VideoStage::TakePictures(const ShowPicture &show, const std::function<void(engine::core::Name)> &drop) {
		for (const engine::core::Name texture : Dropped) {
			drop(texture);
		}
		Dropped.clear();

		size_t taken = 0;
		for (auto &[entity, player] : Players) {
			VideoPicture *picture = player->Picture.get();
			if (picture == nullptr ||
				picture->Phase.load(std::memory_order_acquire) != VideoPicture::Step::Ready) {
				continue;
			}
			const engine::video::VideoInfo &info = picture->Clip->Info();
			show(player->Texture, info.Width, info.Height, picture->Pixels);
			player->ShownFrame = picture->Frame;
			picture->Phase.store(VideoPicture::Step::Idle, std::memory_order_relaxed);
			++taken;
		}
		return taken;
	}

	bool VideoStage::Upload(engine::render::Renderer &renderer, engine::core::Name owner) {
		const bool dropping = !Dropped.empty();
		const size_t shown = TakePictures(
			[&](
				engine::core::Name texture, uint32_t width, uint32_t height, std::span<const std::byte> pixels
			) {
				engine::assets::TextureData shape;
				shape.Width = width;
				shape.Height = height;
				shape.Format = engine::assets::TextureFormat::RGBA8;
				if (!renderer.RefillTexture(texture, shape, pixels, owner)) {
					ENGINE_WARN_EVERY(5.0, "video: no texture for a {}x{} picture", width, height);
				}
			},
			[&](engine::core::Name texture) { (void)renderer.DropTexture(texture, owner); }
		);
		return dropping || shown > 0;
	}

	bool VideoStage::WantsVoice() const {
		return std::any_of(Players.begin(), Players.end(), [](const auto &entry) {
			return entry.second->Running && entry.second->Loaded.Sound != nullptr;
		});
	}

	size_t VideoStage::Voices() const {
		size_t voices = 0;
		for (const auto &[entity, player] : Players) {
			voices += player->Sound.has_value() ? 1 : 0;
		}
		return voices;
	}

	bool VideoStage::Close(engine::audio::AudioMixer &mixer, const Voice &voice) {
		auto &queue = mixer.Commands();
		if (queue.Free() < 3) {
			return false;
		}
		Command command;
		command.Kind = CommandKind::Stop;
		command.Target = voice.Player;
		(void)queue.Post(command);

		command.Kind = CommandKind::RemoveNode;
		(void)queue.Post(command);
		command.Target = voice.Fader;
		(void)queue.Post(command);
		return true;
	}

	void VideoStage::Silence(engine::audio::AudioMixer &mixer) {
		for (auto &[entity, player] : Players) {
			ReleaseVoice(*player);
			player->Drift = 0.0;
		}
		std::erase_if(Closing, [&](const Voice &voice) { return Close(mixer, voice); });
	}

	bool VideoStage::Clear(engine::audio::AudioMixer *mixer) {
		for (auto &[entity, player] : Players) {
			ReleasePicture(*player);
			ReleaseVoice(*player);
		}
		Players.clear();
		if (mixer != nullptr) {
			std::erase_if(Closing, [&](const Voice &voice) { return Close(*mixer, voice); });
		}
		return Closing.empty();
	}

	void
	VideoStage::SyncAudio(const engine::ecs::Store &store, engine::audio::AudioMixer &mixer, double seconds) {
		ENGINE_PROFILE_CAT("client::VideoStage::SyncAudio", engine::core::ProfileCategory::Audio);

		std::erase_if(Closing, [&](const Voice &voice) { return Close(mixer, voice); });

		auto &queue = mixer.Commands();
		const uint64_t clock = mixer.Clock();
		const double rate = static_cast<double>(mixer.Format().SampleRate);
		ClockStill = clock == LastClock ? ClockStill + seconds : 0.0;
		LastClock = clock;

		const auto *audio = store.Resource<engine::scene::AudioState>();
		const float master = audio == nullptr ? 1.0f : std::max(audio->MasterVolume, 0.0f);

		for (auto &[entity, player] : Players) {
			player->SinceReseat += seconds;
			player->Drift = 0.0;

			const engine::audio::SampleBuffer *track = player->Loaded.Sound.get();
			const double trackStart = track == nullptr ? 0.0 : player->Loaded.Clip->Info().AudioStartSeconds;
			const bool audible =
				player->Running && track != nullptr && player->Position < trackStart + track->Seconds();
			if (!audible) {
				ReleaseVoice(*player);
				continue;
			}

			if (!player->Sound.has_value()) {
				if (queue.Free() < OPEN_COMMANDS) {
					continue;
				}
				player->Sound = Open(mixer, player->Loaded.Sound);
				player->Jumped = true;
			}
			Voice &voice = *player->Sound;

			// Posted before the start, so a quiet video does not begin loud.
			const float level = player->Volume * master;
			if (std::abs(voice.Level - level) > VIDEO_GAIN_EPSILON) {
				Command command;
				command.Kind = CommandKind::SetGain;
				command.Target = voice.Fader;
				command.Value = level;
				if (queue.Post(command)) {
					voice.Level = level;
				}
			}

			if (!player->Jumped && ClockStill < CLOCK_STALLED_SECONDS) {
				const double heard =
					voice.AtSeconds +
					(static_cast<double>(clock) - static_cast<double>(voice.AtSample)) / rate;
				const double drift = heard - player->Position;
				if (std::abs(drift) <= DRIFT_MAXIMUM) {
					player->Drift = std::abs(drift) < DRIFT_IGNORED ? 0.0 : drift;
				} else if (player->SinceReseat >= RESEAT_SECONDS) {
					player->Jumped = true;
				}
			}

			if (!player->Jumped || queue.Free() < 2) {
				continue;
			}

			// What the picture will show when the start lands, as a place in
			// the track. A track that begins later than that waits for it.
			const uint64_t ahead = mixer.Format().SampleRate / VIDEO_START_DELAY_DIVISOR;
			const double startsAt = player->Position + static_cast<double>(ahead) / rate;
			const double into = startsAt - trackStart;
			const uint64_t wait = into < 0.0 ? static_cast<uint64_t>(-into * rate) : 0;

			Command command;
			command.Kind = CommandKind::Seek;
			command.Target = voice.Player;
			command.AtSample = clock + ahead;
			command.CursorFrames = std::min(
				std::max(into, 0.0) * track->Format().SampleRate, static_cast<double>(track->Frames())
			);
			(void)queue.Post(command);

			command = {};
			command.Kind = CommandKind::Play;
			command.Target = voice.Player;
			command.AtSample = clock + ahead + wait;
			command.RetainDeadline = true;
			(void)queue.Post(command);

			voice.AtSample = clock + ahead;
			voice.AtSeconds = startsAt;
			player->Jumped = false;
			player->SinceReseat = 0.0;
		}
	}

	VideoStage::Voice VideoStage::Open(
		engine::audio::AudioMixer &mixer, const std::shared_ptr<const engine::audio::SampleBuffer> &track
	) {
		auto &queue = mixer.Commands();
		Voice voice;
		voice.Player = queue.Allocate();
		voice.Fader = queue.Allocate();

		Command command;
		command.Kind = CommandKind::AddNode;
		command.Target = voice.Player;
		command.Node = NodeKind::Player;
		(void)queue.Post(command);
		command.Target = voice.Fader;
		command.Node = NodeKind::Fader;
		(void)queue.Post(command);

		command = {};
		command.Kind = CommandKind::Connect;
		command.Target = voice.Player;
		command.Second = voice.Fader;
		(void)queue.Post(command);
		command.Target = voice.Fader;
		command.Second = mixer.Graph().Output();
		(void)queue.Post(command);

		command = {};
		command.Kind = CommandKind::SetSound;
		command.Target = voice.Player;
		command.Sound = track;
		(void)queue.Post(command);
		return voice;
	}
}

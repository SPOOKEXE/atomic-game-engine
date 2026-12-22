#pragma once

// arch-waiver public-header: forward client API. The shipped client and Studio
// both play videos through this one contract.

// Where a delivered video becomes pictures and sound.
//
// `gui` names a video and emits a draw of a texture that belongs to the
// element. `engine::video` opens and decodes the file. Neither knows the other,
// and a server has neither a decoder nor a mixer to run, so the client is the
// seam, as it is for `Sounds.hpp`.
//
// - `VideoCatalogue` is what arrived, by the manifest's name.
// - `VideoWorker` is where files are opened and pictures decoded.
// - `VideoLibrary` is those two and the files staged beside the program, which
//   is what a program holds one of.
// - `VideoStage` is what is playing in one world: a clock, one picture and one
//   voice per `VideoFrame`.
//
// **The clock never waits for the decoder.** Each frame asks for the picture
// that is due. A decoder still busy with an older one finishes it, and the next
// request skips whatever fell in between, so a slow machine drops pictures and
// keeps the length and the sound right.
//
// **The picture follows the sound.** A device's clock is not the frame clock.
// The stage leans its own clock towards the voice, and moves the voice only
// when the two have come far apart.
//
// @client

#include <engine/audio/Graph.hpp>
#include <engine/audio/Mixer.hpp>
#include <engine/audio/Sample.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/video/Clip.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine::render {
	class Renderer;
}

namespace client {

	// A video ready to play.
	//
	// @since v0.27
	struct LoadedVideo {
		std::shared_ptr<const engine::video::VideoClip> Clip;

		// The sound track in the device's format, or null for a silent video.
		std::shared_ptr<const engine::audio::SampleBuffer> Sound;

		// How much of the file itself is in memory. Zero for one read from disk.
		size_t FileBytes = 0;

		// What this holds in memory: the file, if it is there, and the sound.
		size_t HeldBytes() const;
	};

	// The most memory the opened videos of one program may hold between them.
	//
	// A game names videos without a limit and each may state twenty minutes of
	// sound, which is decoded whole. Past this, videos no element names go
	// first, then a new video loses its sound, then it does not open.
	//
	// @since v0.28
	inline constexpr size_t MAXIMUM_VIDEO_HELD_BYTES = 512u * 1024u * 1024u;

	// The most videos one program keeps open. Each read from disk holds a file
	// handle, and a process has few. Past this, videos no element names go first,
	// then a new video does not open.
	//
	// @since v0.28
	inline constexpr size_t MAXIMUM_OPEN_VIDEOS = 128;

	// The most pixels one world's videos decode into at once, which is sixteen
	// 1080p pictures. An element past it stays blank until another lets go.
	//
	// @since v0.28
	inline constexpr size_t MAXIMUM_VIDEO_LIVE_PIXELS = size_t{16} * engine::video::MAXIMUM_VIDEO_PIXELS;

	// Opens a delivered video and decodes its sound track.
	//
	// @param bytes   The asset, as delivered.
	// @param format  What the device mixes in, so the graph never resamples.
	// @param failure Why it was refused. Untouched on success.
	// @return The video, or nothing for a file this engine does not decode. A
	//         sound track it cannot decode leaves the video silent.
	// @since v0.27
	std::optional<LoadedVideo> OpenVideo(
		std::span<const std::byte> bytes, const engine::audio::AudioFormat &format, std::string &failure
	);

	// The same for a file that is read as it plays.
	//
	// @param file Where the pictures are read from, for as long as the video
	//             lives.
	// @since v0.28
	std::optional<LoadedVideo>
	OpenVideo(engine::video::VideoFile file, const engine::audio::AudioFormat &format, std::string &failure);

	// The videos this client has, by the name the manifest published them under.
	//
	// @since v0.27
	class VideoCatalogue {
	  public:
		// Registers an opened video. Every element playing it shares it.
		//
		// @return False for an invalid name or a video with no clip.
		bool Add(engine::core::Name name, LoadedVideo video);

		// Drops every video no stage is holding.
		//
		// @return The names dropped.
		// @since v0.28
		std::vector<engine::core::Name> ReleaseUnused();

		// What the registered videos hold in memory.
		//
		// @since v0.28
		size_t HeldBytes() const;

		// What a `VideoFrame.Video` resolves to, or null while it has not
		// arrived.
		const LoadedVideo *Find(engine::core::Name name) const;

		// How many videos are registered.
		size_t Count() const {
			return ByName.size();
		}

	  private:
		struct Entry {
			engine::core::Name Name;
			LoadedVideo Video;
		};
		std::unordered_map<uint32_t, Entry> ByName;
	};

	struct VideoPicture;

	// A file that finished opening.
	struct OpenedVideo {
		engine::core::Name Name;

		// Nothing when the file was refused, and then `Failure` says why.
		std::optional<LoadedVideo> Video;
		std::string Failure;
	};

	// The decoding every stage of a process shares, off the caller's thread.
	//
	// One thread decodes pictures and another opens files, because opening
	// decodes a whole sound track and the videos already playing cannot wait for
	// that. Pictures are decoded a budget at a time and then go to the end of
	// the queue, so one long seek does not hold up the other videos. Neither
	// thread exists until it has something to do.
	//
	// @since v0.27
	class VideoWorker {
	  public:
		VideoWorker();
		~VideoWorker();

		VideoWorker(const VideoWorker &) = delete;
		VideoWorker &operator=(const VideoWorker &) = delete;

		// Queues a picture. The worker owns it until `VideoPicture` says ready.
		void Submit(std::shared_ptr<VideoPicture> picture);

		// Opens a file. `TakeOpened` answers it.
		//
		// @param name      What to register it under.
		// @param file      The file.
		// @param fileBytes `LoadedVideo::FileBytes`.
		// @param format    As `OpenVideo`.
		void Open(
			engine::core::Name name,
			engine::video::VideoFile file,
			size_t fileBytes,
			const engine::audio::AudioFormat &format
		);

		// The files that finished opening since the last call.
		std::vector<OpenedVideo> TakeOpened();

	  private:
		struct State;
		std::unique_ptr<State> Data;
	};

	// Every video a program can show, from the moment its file arrives.
	//
	// @since v0.27
	class VideoLibrary {
	  public:
		// Opens files and decodes pictures on the calling thread from now on, for
		// a run that has to repeat exactly.
		void DecodeInline() {
			Inline = true;
		}

		// Finds the `.mpg` files staged beside the program. Each answers to
		// `video/<file name>`.
		void IndexPackaged();

		// Opens a file. It is in the catalogue after a later `Pump`, or at once
		// when decoding inline.
		//
		// @param name   The content name it answers to.
		// @param bytes  The file.
		// @param format What the device mixes in.
		void
		Open(engine::core::Name name, std::vector<std::byte> bytes, const engine::audio::AudioFormat &format);

		// The same for a file read from disk as it plays.
		//
		// @param file The file. Read from other threads.
		// @since v0.28
		void Open(
			engine::core::Name name, engine::video::VideoFile file, const engine::audio::AudioFormat &format
		);

		// The delivered videos dropped to make room since the last call. Whoever
		// asked for one asks again the next time something names it.
		//
		// @since v0.28
		std::vector<engine::core::Name> TakeReleased();

		// Opens the packaged files a world names and no world named before.
		void OpenNamed(engine::ecs::Store &store, const engine::audio::AudioFormat &format);

		// Moves what finished opening into the catalogue, and says why when a
		// file was refused.
		void Pump();

		const VideoCatalogue &Catalogue() const {
			return Opened;
		}

		// What a `VideoStage` decodes on.
		VideoWorker *Worker() {
			return Inline ? nullptr : &Decoding;
		}

	  private:
		struct PackagedFile {
			std::filesystem::path Path;
			bool Opened = false;
		};

		void Add(OpenedVideo opened);
		void Open(
			engine::core::Name name,
			engine::video::VideoFile file,
			size_t fileBytes,
			const engine::audio::AudioFormat &format
		);

		VideoCatalogue Opened;
		VideoWorker Decoding;
		std::unordered_map<uint32_t, PackagedFile> Packaged;
		std::vector<engine::core::Name> Released;
		bool Inline = false;
	};

	// Whether a stage may change what it plays.
	enum class VideoAuthority : uint8_t {
		// A running game. The end of a video clears `Playing`, and scripts hear
		// about it.
		Run,

		// An edited document. Videos preview and nothing authored is written.
		Edit,
	};

	// The videos playing in one world.
	//
	// **Only an element that is drawn plays.** One whose collector is off, that
	// is hidden, or that sits in storage holds its place in silence, and after a
	// moment its texture and decoder go. It carries on when it is drawn again.
	//
	// @since v0.27
	class VideoStage {
	  public:
		// @param worker Where pictures are decoded. Null decodes on the calling
		//        thread, which is what a run that must repeat exactly wants.
		explicit VideoStage(VideoWorker *worker = nullptr);
		~VideoStage();

		VideoStage(VideoStage &&) noexcept;
		VideoStage &operator=(VideoStage &&) noexcept;

		// Moves every video on by one frame of time.
		//
		// Reads `VideoSource`, `VideoPlaying` and where the layout put each
		// element. Writes `VideoPlayback`, and in a running game `VideoPlaying`
		// and the world's `VideoEvents`.
		//
		// @param store     The world.
		// @param catalogue What a `Video` resolves to.
		// @param seconds   Time since the last call.
		// @param authority Whether this is a running game.
		void Advance(
			engine::ecs::Store &store,
			const VideoCatalogue &catalogue,
			double seconds,
			VideoAuthority authority = VideoAuthority::Run
		);

		// Brings the mixer into line with what `Advance` decided.
		//
		// Posts only differences, and records a command only when the queue took
		// it, for the reasons `SoundStage::Sync` gives.
		//
		// @param store   The world, for its master volume.
		// @param mixer   Where the commands go. The same one every time until
		//                `Clear`.
		// @param seconds What `Advance` was given.
		void SyncAudio(const engine::ecs::Store &store, engine::audio::AudioMixer &mixer, double seconds);

		// Receives a picture: the texture's name, its size and its RGBA8 pixels,
		// which are only valid during the call.
		using ShowPicture = std::function<
			void(engine::core::Name texture, uint32_t width, uint32_t height, std::span<const std::byte>)>;

		// Hands out the pictures that became ready and the textures nothing
		// draws any more.
		//
		// @param show Called once for each new picture.
		// @param drop Called once for each texture to release.
		// @return How many pictures were handed out.
		size_t TakePictures(const ShowPicture &show, const std::function<void(engine::core::Name)> &drop);

		// `TakePictures` into a renderer's texture table.
		//
		// @param owner The world's residency namespace.
		// @return Whether any texture changed.
		bool Upload(engine::render::Renderer &renderer, engine::core::Name owner);

		// Takes every voice out of the mixer and leaves the videos where they
		// are. The next `SyncAudio` brings back the ones still playing.
		void Silence(engine::audio::AudioMixer &mixer);

		// Forgets every video. Nodes the queue has no room to remove are kept for
		// the next `Clear` or `SyncAudio`.
		//
		// @param mixer Where the commands go, or null when there is no device.
		// @return Whether no node is left in the mixer.
		bool Clear(engine::audio::AudioMixer *mixer);

		// How many `VideoFrame`s are known.
		size_t Count() const {
			return Players.size();
		}

		// Whether any of them is playing something to hear, which is when a
		// device is worth opening.
		bool WantsVoice() const;

		// How many of them have a voice in the mixer.
		size_t Voices() const;

	  private:
		struct Player;
		struct Voice;

		void AdvanceOne(
			engine::ecs::Store &store,
			engine::ecs::Entity instance,
			const VideoCatalogue &catalogue,
			double seconds,
			VideoAuthority authority
		);
		void RequestPicture(Player &player);
		void ReleasePicture(Player &player);
		void ReleaseVoice(Player &player);

		// The caller has checked that the queue has room.
		Voice Open(
			engine::audio::AudioMixer &mixer, const std::shared_ptr<const engine::audio::SampleBuffer> &track
		);

		// @return False when the queue has no room, and then nothing was posted.
		bool Close(engine::audio::AudioMixer &mixer, const Voice &voice);

		VideoWorker *Worker = nullptr;
		std::unordered_map<uint64_t, std::unique_ptr<Player>> Players;

		// Voices waiting to be taken out of the mixer.
		std::vector<Voice> Closing;

		// Textures `TakePictures` has yet to say are finished with.
		std::vector<engine::core::Name> Dropped;

		// Reused by `Advance`.
		std::vector<engine::ecs::Entity> Found;
		uint64_t Pass = 0;

		// The mixer's clock as last read, and for how long it has stood there.
		//@{
		uint64_t LastClock = 0;
		double ClockStill = 0.0;
		//@}
	};
}

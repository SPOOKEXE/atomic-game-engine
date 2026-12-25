#include <engine/video/Clip.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string_view>
#include <utility>

// The MPEG-1 program stream, walked once.
//
// Two layers. The container is a run of packets, each a start code and a 16-bit
// length. The video packets joined together are the elementary stream, which is
// a run of start codes with no lengths at all. Both walks are linear, and a
// length is compared with the bytes that arrived before anything moves by it.

namespace engine::video {
	namespace {
		constexpr uint8_t PICTURE_START = 0x00;
		constexpr uint8_t SEQUENCE_START = 0xB3;
		constexpr uint8_t EXTENSION_START = 0xB5;
		constexpr uint8_t SEQUENCE_END = 0xB7;
		constexpr uint8_t PROGRAM_END = 0xB9;
		constexpr uint8_t PACK_START = 0xBA;
		constexpr uint8_t SYSTEM_START = 0xBB;
		constexpr uint8_t VIDEO_PACKET = 0xE0;
		constexpr uint8_t AUDIO_PACKET = 0xC0;

		// A start code is 00 00 01 and one byte that names it.
		constexpr size_t START_CODE_BYTES = 4;

		// The start code every picture stream is closed with, whether or not its
		// file ends in one.
		constexpr std::array<uint8_t, START_CODE_BYTES> STREAM_END = {0, 0, 1, SEQUENCE_END};

		// What follows an MPEG-1 pack's start code: a clock and a rate.
		constexpr size_t PACK_BODY_BYTES = 8;

		// The format allows at most this many 0xFF bytes before a packet header.
		constexpr size_t MAXIMUM_STUFFING_BYTES = 16;

		// Timestamps count in 90 kHz ticks and wrap at 33 bits.
		constexpr double TICKS_PER_SECOND = 90000.0;

		// The frame rates a sequence header's 4-bit code names.
		constexpr std::array<double, 9> FRAME_RATES = {
			0.0, 24000.0 / 1001.0, 24.0, 25.0, 30000.0 / 1001.0, 30.0, 50.0, 60000.0 / 1001.0, 60.0
		};

		// The 3-bit picture types. D pictures (4) belong to a stream kind nobody
		// authors and are skipped like the reserved values.
		enum class PictureType : uint8_t {
			Intra = 1,
			Predicted = 2,
			Bidirectional = 3,
		};

		// Bytes looked at in order, held a window at a time.
		class Window {
		  public:
			using Source = std::function<bool(size_t offset, std::span<std::byte> into)>;

			Window(size_t bytes, Source source) : Length(bytes), Fill(std::move(source)) {}

			size_t size() const {
				return Length;
			}

			// The byte at `offset`, which is below `size()`. Zero once the
			// source has failed, which `Failed` then says.
			uint8_t At(size_t offset) {
				if (offset - Begin >= Held.size()) Load(offset);
				return static_cast<uint8_t>(Held[offset - Begin]);
			}

			bool Failed() const {
				return Broken;
			}

		  private:
			static constexpr size_t WINDOW_BYTES = 64 * 1024;

			void Load(size_t offset) {
				Begin = offset;
				Held.assign(std::min(WINDOW_BYTES, Length - offset), std::byte{0});
				if (!Broken && !Fill(offset, Held)) {
					Broken = true;
					std::fill(Held.begin(), Held.end(), std::byte{0});
				}
			}

			size_t Length = 0;
			Source Fill;
			std::vector<std::byte> Held;
			size_t Begin = 0;
			bool Broken = false;
		};

		uint8_t At(Window &bytes, size_t offset) {
			return bytes.At(offset);
		}

		// The offset of the next start code at or after `from`, or the size of
		// `bytes` when there is none.
		size_t NextStartCode(Window &bytes, size_t from) {
			// The last two bytes are carried along rather than read again, so the
			// walk only ever moves the window forwards.
			uint32_t last = 0xFFFFFF;
			for (size_t at = from; at + 1 < bytes.size(); ++at) {
				last = ((last << 8) | At(bytes, at)) & 0xFFFFFF;
				if (last == 1) return at - 2;
			}
			return bytes.size();
		}

		// A packet's payload, as a range of the file, and the time stamped on it.
		struct Payload {
			size_t Begin = 0;
			size_t End = 0;
			std::optional<double> Seconds;
		};

		// Reads the MPEG-1 packet header in `[begin, end)`. Nothing for one that
		// is not legal.
		std::optional<Payload> ReadPacket(Window &packet, size_t begin, size_t end) {
			size_t at = begin;
			while (at < end && at - begin < MAXIMUM_STUFFING_BYTES && At(packet, at) == 0xFF)
				++at;
			// Buffer size, two bytes that only a set-top box needs.
			if (at < end && (At(packet, at) & 0xC0) == 0x40) at += 2;
			if (at >= end) return std::nullopt;

			const uint8_t marker = At(packet, at);
			if (marker == 0x0F) return Payload{at + 1, end, std::nullopt};

			const bool presentation = (marker & 0xF0) == 0x20;
			const bool both = (marker & 0xF0) == 0x30;
			const size_t header = both ? 10 : 5;
			if ((!presentation && !both) || end - at < header) return std::nullopt;

			const uint64_t ticks = (static_cast<uint64_t>(marker & 0x0E) << 29) |
								   (static_cast<uint64_t>(At(packet, at + 1)) << 22) |
								   (static_cast<uint64_t>(At(packet, at + 2) & 0xFE) << 14) |
								   (static_cast<uint64_t>(At(packet, at + 3)) << 7) |
								   (static_cast<uint64_t>(At(packet, at + 4)) >> 1);
			return Payload{at + header, end, static_cast<double>(ticks) / TICKS_PER_SECOND};
		}

		// One picture as it sits in the elementary stream.
		struct CodedPicture {
			PictureType Type = PictureType::Intra;
			size_t Begin = 0;
			size_t End = 0;
		};

		// The fields of a sequence header this engine uses.
		struct SequenceHeader {
			uint32_t Width = 0;
			uint32_t Height = 0;
			uint8_t RateCode = 0;

			bool operator==(const SequenceHeader &) const = default;
		};
	}

	// Fills a `VideoClip` from a file. A struct of steps rather than one function
	// because each step has its own refusals.
	struct ClipBuilder {
		VideoClip Clip;
		std::string &Failure;
		std::optional<double> VideoStart = std::nullopt;
		std::optional<double> AudioStart = std::nullopt;
		SequenceHeader Header = {};
		bool HaveHeader = false;

		bool Refuse(std::string_view reason) {
			Failure = reason;
			return false;
		}

		// Finds the two elementary streams in the container.
		bool Demultiplex(Window &bytes) {
			if (bytes.size() < START_CODE_BYTES + PACK_BODY_BYTES || NextStartCode(bytes, 0) != 0 ||
				At(bytes, 3) != PACK_START)
				return Refuse("not an MPEG program stream");

			size_t at = 0;
			while ((at = NextStartCode(bytes, at)) < bytes.size()) {
				const uint8_t code = At(bytes, at + 3);
				at += START_CODE_BYTES;
				if (code == PROGRAM_END) break;
				if (code == PACK_START) {
					if (bytes.size() - at < PACK_BODY_BYTES) break;
					if ((At(bytes, at) & 0xC0) == 0x40) return Refuse("MPEG-2 streams are not supported");
					at += PACK_BODY_BYTES;
					continue;
				}
				// Below the system codes is elementary data, so the walk lost its
				// place. The next start code is the only thing left to trust.
				if (code < SYSTEM_START) continue;
				if (bytes.size() - at < 2) break;
				const size_t length = (static_cast<size_t>(At(bytes, at)) << 8) | At(bytes, at + 1);
				at += 2;
				if (bytes.size() - at < length) break;
				if (code == VIDEO_PACKET || code == AUDIO_PACKET) {
					const bool video = code == VIDEO_PACKET;
					if (const auto payload = ReadPacket(bytes, at, at + length); payload.has_value()) {
						VideoClip::Track &track = video ? Clip.Video : Clip.Audio;
						auto &start = video ? VideoStart : AudioStart;
						if (!start.has_value() && track.Bytes == 0) start = payload->Seconds;
						if (payload->End > payload->Begin) {
							if (Clip.Video.Runs.size() + Clip.Audio.Runs.size() >= MAXIMUM_VIDEO_PACKETS)
								return Refuse("the video has more packets than this engine reads");
							track.Runs.push_back({static_cast<uint32_t>(payload->Begin), track.Bytes});
							track.Bytes += static_cast<uint32_t>(payload->End - payload->Begin);
						}
					}
				}
				at += length;
			}
			if (Clip.Video.Bytes == 0) return Refuse("the file holds no video stream");
			// Closes the last picture, so every picture ends at a start code.
			// `VideoClip::Read` supplies the bytes, which no file holds.
			Clip.Video.Bytes += static_cast<uint32_t>(STREAM_END.size());
			return true;
		}

		bool ReadSequence(Window &video, size_t at) {
			if (video.size() - at < START_CODE_BYTES) return Refuse("the video header is cut short");
			const SequenceHeader read{
				.Width = (static_cast<uint32_t>(At(video, at)) << 4) | (At(video, at + 1) >> 4),
				.Height = (static_cast<uint32_t>(At(video, at + 1) & 0x0F) << 8) | At(video, at + 2),
				.RateCode = static_cast<uint8_t>(At(video, at + 3) & 0x0F),
			};
			if (HaveHeader) {
				return read == Header || Refuse("the video changes size or frame rate part way through");
			}
			if (read.Width == 0 || read.Height == 0) return Refuse("the video has no picture size");
			if (read.Width > MAXIMUM_VIDEO_SIDE || read.Height > MAXIMUM_VIDEO_SIDE ||
				read.Width * read.Height > MAXIMUM_VIDEO_PIXELS)
				return Refuse("the picture is larger than this engine decodes");
			if (read.RateCode == 0 || read.RateCode >= FRAME_RATES.size())
				return Refuse("the video states no usable frame rate");
			Header = read;
			HaveHeader = true;
			return true;
		}

		// Finds every picture, in the order it is stored.
		bool FindPictures(Window &video, std::vector<CodedPicture> &pictures) {
			bool open = false;
			const auto close = [&](size_t at) {
				if (open) pictures.back().End = at + START_CODE_BYTES;
				open = false;
			};
			for (size_t at = NextStartCode(video, 0); at < video.size();) {
				const uint8_t code = At(video, at + 3);
				const size_t body = at + START_CODE_BYTES;
				if (code == SEQUENCE_START) {
					close(at);
					if (!HaveHeader) Clip.Sequence = static_cast<uint32_t>(at);
					if (!ReadSequence(video, body)) return false;
				} else if (code == EXTENSION_START && !open) {
					return Refuse("MPEG-2 video is not supported");
				} else if (code == PICTURE_START) {
					close(at);
					const uint8_t type = video.size() - body < 2 ? 0 : (At(video, body + 1) >> 3) & 0x07;
					if (HaveHeader && type >= static_cast<uint8_t>(PictureType::Intra) &&
						type <= static_cast<uint8_t>(PictureType::Bidirectional)) {
						if (pictures.size() >= MAXIMUM_VIDEO_PICTURES)
							return Refuse("the video has more pictures than this engine reads");
						pictures.push_back({static_cast<PictureType>(type), body, body});
						open = true;
					}
				} else if (code >= SEQUENCE_START) {
					close(at);
				}
				at = NextStartCode(video, body);
			}
			return HaveHeader || Refuse("the video has no header");
		}

		// Turns stored order into shown order.
		//
		// A picture that others are predicted from is stored before the
		// bidirectional pictures shown in front of it, so it waits here until
		// the next one arrives.
		bool OrderPictures(const std::vector<CodedPicture> &pictures) {
			bool waiting = false;
			const auto show = [&] {
				if (waiting) Clip.Frames.push_back({static_cast<uint32_t>(Clip.References.size() - 1), 0, 0});
				waiting = false;
			};
			for (const CodedPicture &picture : pictures) {
				const size_t size = picture.End - picture.Begin;
				if (size > MAXIMUM_PICTURE_BYTES)
					return Refuse("a picture is larger than this engine decodes");
				const auto begin = static_cast<uint32_t>(picture.Begin);
				const auto bytes = static_cast<uint32_t>(size);
				const auto next = static_cast<uint32_t>(Clip.References.size());
				switch (picture.Type) {
				case PictureType::Intra:
					show();
					Clip.References.push_back({begin, bytes, next});
					waiting = true;
					break;
				case PictureType::Predicted:
					// Nothing to predict from yet. A stream cut from a longer one
					// starts this way.
					if (next == 0) break;
					show();
					Clip.References.push_back({begin, bytes, Clip.References.back().Intra});
					waiting = true;
					break;
				case PictureType::Bidirectional:
					if (next < 2) break;
					Clip.Frames.push_back({next - 1, begin, bytes});
					break;
				}
			}
			show();
			return !Clip.Frames.empty() || Refuse("the video has no picture that can be shown");
		}

		bool Build(VideoFile file) {
			if (file.Bytes > MAXIMUM_VIDEO_BYTES) return Refuse("the file is larger than this engine reads");
			Clip.File = std::move(file);
			Window container(
				static_cast<size_t>(Clip.File.Bytes),
				[this](size_t offset, std::span<std::byte> into) { return Clip.File.Read(offset, into); }
			);
			const bool split = Demultiplex(container);
			if (container.Failed()) return Refuse("the file could not be read");
			if (!split) return false;

			std::vector<CodedPicture> pictures;
			Window video(Clip.Video.Bytes, [this](size_t offset, std::span<std::byte> into) {
				return Clip.Read(Clip.Video, offset, into);
			});
			const bool found = FindPictures(video, pictures);
			if (video.Failed()) return Refuse("the file could not be read");
			if (!found || !OrderPictures(pictures)) return false;

			VideoInfo &facts = Clip.Facts;
			facts.Width = Header.Width;
			facts.Height = Header.Height;
			facts.FramesPerSecond = FRAME_RATES[Header.RateCode];
			facts.FrameCount = static_cast<uint32_t>(Clip.Frames.size());
			facts.DurationSeconds = facts.FrameCount / facts.FramesPerSecond;
			// A gap longer than the video itself is a broken clock and not an
			// offset somebody meant.
			if (VideoStart.has_value() && AudioStart.has_value()) {
				const double offset = *AudioStart - *VideoStart;
				if (std::abs(offset) < facts.DurationSeconds) facts.AudioStartSeconds = offset;
			}
			return true;
		}
	};

	bool VideoClip::Read(const Track &track, size_t offset, std::span<std::byte> into) const {
		if (offset > track.Bytes || into.size() > track.Bytes - offset) return false;
		const size_t held = &track == &Video ? track.Bytes - STREAM_END.size() : track.Bytes;

		// The last run that starts at or before the offset.
		auto run = std::upper_bound(
			track.Runs.begin(), track.Runs.end(), offset, [](size_t wanted, const Track::Run &candidate) {
				return wanted < candidate.Stream;
			}
		);
		while (!into.empty() && offset < held) {
			const Track::Run &from = *std::prev(run);
			const size_t end = run == track.Runs.end() ? held : run->Stream;
			const size_t count = std::min(into.size(), end - offset);
			if (!File.Read(from.File + (offset - from.Stream), into.first(count))) return false;
			into = into.subspan(count);
			offset += count;
			if (run != track.Runs.end()) ++run;
		}
		for (; !into.empty(); into = into.subspan(1), ++offset)
			into.front() = static_cast<std::byte>(STREAM_END[offset - held]);
		return true;
	}

	std::vector<std::byte> VideoClip::ReadAudio() const {
		std::vector<std::byte> bytes(Audio.Bytes);
		if (!Read(Audio, 0, bytes)) bytes.clear();
		return bytes;
	}

	std::shared_ptr<const VideoClip> VideoClip::Open(std::span<const std::byte> bytes, std::string &failure) {
		if (bytes.size() > MAXIMUM_VIDEO_BYTES)
			return Open(VideoFile{.Bytes = bytes.size(), .Read = {}}, failure);
		auto held = std::make_shared<const std::vector<std::byte>>(bytes.begin(), bytes.end());
		VideoFile file{.Bytes = held->size(), .Read = {}};
		file.Read = [held = std::move(held)](uint64_t offset, std::span<std::byte> into) {
			if (offset > held->size() || into.size() > held->size() - offset) return false;
			std::copy_n(held->begin() + static_cast<ptrdiff_t>(offset), into.size(), into.begin());
			return true;
		};
		return Open(std::move(file), failure);
	}

	std::shared_ptr<const VideoClip> VideoClip::Open(VideoFile file, std::string &failure) {
		std::string reason;
		ClipBuilder builder{.Clip = {}, .Failure = reason};
		if (!builder.Build(std::move(file))) {
			failure = std::move(reason);
			return nullptr;
		}
		return std::make_shared<const VideoClip>(std::move(builder.Clip));
	}

	uint32_t VideoClip::FrameAt(double seconds) const {
		if (!(seconds > 0.0)) return 0;
		// A time taken from a frame index must land on that frame, and the
		// division that made it may have rounded just under.
		constexpr double ROUNDING_FRAMES = 1.0e-6;
		const double frame = std::floor(seconds * Facts.FramesPerSecond + ROUNDING_FRAMES);
		const uint32_t last = Facts.FrameCount - 1;
		return frame >= last ? last : static_cast<uint32_t>(frame);
	}
}

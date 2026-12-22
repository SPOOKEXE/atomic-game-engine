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

		uint8_t At(std::span<const std::byte> bytes, size_t offset) {
			return static_cast<uint8_t>(bytes[offset]);
		}

		// The offset of the next start code at or after `from`, or the size of
		// `bytes` when there is none.
		size_t NextStartCode(std::span<const std::byte> bytes, size_t from) {
			for (size_t at = from; at + START_CODE_BYTES <= bytes.size(); ++at) {
				if (At(bytes, at) == 0 && At(bytes, at + 1) == 0 && At(bytes, at + 2) == 1) return at;
			}
			return bytes.size();
		}

		// A packet's payload and the time stamped on it.
		struct Payload {
			std::span<const std::byte> Bytes;
			std::optional<double> Seconds;
		};

		// Reads an MPEG-1 packet header. Nothing for one that is not legal.
		std::optional<Payload> ReadPacket(std::span<const std::byte> packet) {
			size_t at = 0;
			while (at < packet.size() && at < MAXIMUM_STUFFING_BYTES && At(packet, at) == 0xFF)
				++at;
			// Buffer size, two bytes that only a set-top box needs.
			if (at < packet.size() && (At(packet, at) & 0xC0) == 0x40) at += 2;
			if (at >= packet.size()) return std::nullopt;

			const uint8_t marker = At(packet, at);
			if (marker == 0x0F) return Payload{packet.subspan(at + 1), std::nullopt};

			const bool presentation = (marker & 0xF0) == 0x20;
			const bool both = (marker & 0xF0) == 0x30;
			const size_t header = both ? 10 : 5;
			if ((!presentation && !both) || packet.size() - at < header) return std::nullopt;

			const uint64_t ticks = (static_cast<uint64_t>(marker & 0x0E) << 29) |
								   (static_cast<uint64_t>(At(packet, at + 1)) << 22) |
								   (static_cast<uint64_t>(At(packet, at + 2) & 0xFE) << 14) |
								   (static_cast<uint64_t>(At(packet, at + 3)) << 7) |
								   (static_cast<uint64_t>(At(packet, at + 4)) >> 1);
			return Payload{packet.subspan(at + header), static_cast<double>(ticks) / TICKS_PER_SECOND};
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

		// Splits the container into the two elementary streams.
		bool Demultiplex(std::span<const std::byte> bytes) {
			if (bytes.size() > MAXIMUM_VIDEO_BYTES)
				return Refuse("the file is larger than this engine reads");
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
					if (const auto payload = ReadPacket(bytes.subspan(at, length)); payload.has_value()) {
						auto &stream = video ? Clip.Video : Clip.Audio;
						auto &start = video ? VideoStart : AudioStart;
						if (!start.has_value() && stream.empty()) start = payload->Seconds;
						stream.insert(stream.end(), payload->Bytes.begin(), payload->Bytes.end());
					}
				}
				at += length;
			}
			if (Clip.Video.empty()) return Refuse("the file holds no video stream");
			// Closes the last picture, so every picture ends at a start code.
			for (const uint8_t value : {uint8_t{0}, uint8_t{0}, uint8_t{1}, SEQUENCE_END})
				Clip.Video.push_back(static_cast<std::byte>(value));
			return true;
		}

		bool ReadSequence(size_t at) {
			const std::span<const std::byte> video(Clip.Video);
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
		bool FindPictures(std::vector<CodedPicture> &pictures) {
			const std::span<const std::byte> video(Clip.Video);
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
					if (!ReadSequence(body)) return false;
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

		bool Build(std::span<const std::byte> bytes) {
			std::vector<CodedPicture> pictures;
			if (!Demultiplex(bytes) || !FindPictures(pictures) || !OrderPictures(pictures)) return false;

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

	std::shared_ptr<const VideoClip> VideoClip::Open(std::span<const std::byte> bytes, std::string &failure) {
		std::string reason;
		ClipBuilder builder{.Clip = {}, .Failure = reason};
		if (!builder.Build(bytes)) {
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

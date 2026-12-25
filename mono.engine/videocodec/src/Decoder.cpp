#include <engine/video/Decoder.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <new>
#include <utility>
#include <vector>

// The vendored picture decoder, with its memory supplied by this file.
//
// **Only the picture decoder is used.** pl_mpeg also ships a demuxer, a seek and
// an audio decoder. Those subtract header sizes from lengths in the file and
// resynchronise past the end of their buffer, so hostile bytes make them read
// out of bounds. `Clip.cpp` does the first two jobs with every length checked,
// and `engine::audio::DecodeMp3` does the third.
//
// **The allocator is padded and cleared, and both halves are load-bearing.** A
// corrupt block address of -1 writes up to 16 bytes in front of the first
// plane, and a half-pixel motion vector on the last row reads up to one row past
// the last. The guard holds both. Clearing means a stream that predicts from a
// picture it never sent shows black rather than whatever the heap held.
namespace {
	// More than one row of the widest picture this module decodes.
	constexpr size_t PLANE_GUARD_BYTES = 4096;
	static_assert(PLANE_GUARD_BYTES > engine::video::MAXIMUM_VIDEO_SIDE + 16);

	void *GuardedAllocate(size_t bytes) {
		void *block = std::calloc(1, bytes + 2 * PLANE_GUARD_BYTES);
		if (block == nullptr) throw std::bad_alloc();
		return static_cast<std::byte *>(block) + PLANE_GUARD_BYTES;
	}

	void GuardedFree(void *guarded) {
		if (guarded != nullptr) std::free(static_cast<std::byte *>(guarded) - PLANE_GUARD_BYTES);
	}
}

// clang-format off
#define PLM_NO_STDIO
#define PLM_MALLOC(bytes) GuardedAllocate(bytes)
#define PLM_FREE(block) GuardedFree(block)
// The growing buffers are the demuxer's, which nothing here creates.
#define PLM_REALLOC(block, bytes) nullptr
#define PL_MPEG_IMPLEMENTATION
#include <pl_mpeg.h>
// clang-format on

namespace engine::video {
	namespace {
		// A sequence header with both of its optional tables, which is the most
		// the vendor reads for one.
		constexpr size_t SEQUENCE_HEADER_BYTES = 8 + 2 * 64;

		constexpr uint8_t FIRST_SLICE = 0x01;
		constexpr uint8_t LAST_SLICE = 0xAF;
		constexpr uint8_t USER_DATA = 0xB2;
		constexpr uint8_t EXTENSION = 0xB5;

		// Points a vendor buffer at some bytes. It only ever reads them: its one
		// writer is the discard in `plm_video_decode`, which is never called.
		void Point(plm_buffer_t &buffer, std::span<const uint8_t> bytes) {
			buffer.bytes = const_cast<uint8_t *>(bytes.data());
			buffer.length = buffer.capacity = buffer.total_size = bytes.size();
			buffer.bit_index = 0;
			buffer.has_ended = 0;
		}

		size_t NextStart(std::span<const uint8_t> bytes, size_t from) {
			for (size_t at = from; at + 4 <= bytes.size(); ++at) {
				if (bytes[at] == 0 && bytes[at + 1] == 0 && bytes[at + 2] == 1) return at;
			}
			return bytes.size();
		}

		// BT.601 studio range to full-range RGB, in 16.16 fixed point.
		//@{
		constexpr int LUMA_SCALE = 76309;
		constexpr int RED_FROM_CR = 104597;
		constexpr int GREEN_FROM_CB = 25674;
		constexpr int GREEN_FROM_CR = 53278;
		constexpr int BLUE_FROM_CB = 132201;
		constexpr int FIXED_HALF = 1 << 15;
		//@}

		std::byte Clamp(int fixed) {
			return static_cast<std::byte>(std::clamp((fixed + FIXED_HALF) >> 16, 0, 255));
		}
	}

	struct VideoDecoder::State {
		std::shared_ptr<const VideoClip> Clip;
		plm_video_t *Video = nullptr;

		// The references decoded one after another without a gap. Predicting from
		// anything outside this run would predict from the wrong picture.
		//@{
		uint32_t RunBegin = 0;
		uint32_t RunEnd = 0;
		//@}

		// The picture `CopyRgba` converts, and whether there is one.
		//@{
		plm_frame_t Picture{};
		uint32_t Current = 0;
		bool Ready = false;
		//@}

		uint64_t Decoded = 0;

		// The coded picture being decoded, at most `MAXIMUM_PICTURE_BYTES`.
		std::vector<uint8_t> Payload;

		~State() {
			if (Video != nullptr) plm_video_destroy(Video);
		}

		// Decodes one picture into the vendor's current plane, then rotates the
		// planes the way a reference does.
		//
		// This is the vendor's picture loop with two bounds added. A slice may not
		// start above the row decoding has reached, and a picture may not hold
		// more slices than blocks. Without them a few kilobytes of repeated
		// slices each repaint the whole picture.
		void DecodePicture(uint32_t begin, uint32_t size) {
			++Decoded;
			Payload.resize(size);
			// Shows as damage rather than as an error: zeros decode to no slice,
			// so the picture keeps what the planes held.
			if (!Clip->Read(Clip->Video, begin, std::as_writable_bytes(std::span(Payload))))
				std::fill(Payload.begin(), Payload.end(), uint8_t{0});
			const std::span<const uint8_t> bytes(Payload);
			plm_buffer_t *buffer = Video->buffer;
			Point(*buffer, bytes);
			plm_buffer_skip(buffer, 10); // temporal reference
			Video->picture_type = plm_buffer_read(buffer, 3);
			plm_buffer_skip(buffer, 16); // decoder buffer delay

			const bool bidirectional = Video->picture_type == PLM_VIDEO_PICTURE_TYPE_B;
			const auto readMotion = [&](plm_video_motion_t &motion) {
				motion.full_px = plm_buffer_read(buffer, 1);
				const int code = plm_buffer_read(buffer, 3);
				motion.r_size = std::max(code - 1, 0);
				return code != 0;
			};
			bool legal = true;
			if (Video->picture_type != PLM_VIDEO_PICTURE_TYPE_INTRA)
				legal = readMotion(Video->motion_forward);
			if (bidirectional) legal = readMotion(Video->motion_backward) && legal;

			const plm_frame_t oldest = Video->frame_forward;
			if (!bidirectional) Video->frame_forward = Video->frame_backward;
			if (legal) DecodeSlices(bytes, (buffer->bit_index + 7) >> 3);
			if (bidirectional) {
				Picture = Video->frame_current;
				return;
			}
			Video->frame_backward = Video->frame_current;
			Video->frame_current = oldest;
			Picture = Video->frame_backward;
		}

		void DecodeSlices(std::span<const uint8_t> bytes, size_t from) {
			int reached = 0;
			int slices = 0;
			for (size_t at = NextStart(bytes, from); at < bytes.size();) {
				const uint8_t code = bytes[at + 3];
				const size_t body = at + 4;
				at = NextStart(bytes, body);
				if (code == USER_DATA || code == EXTENSION) continue;
				if (code < FIRST_SLICE || code > LAST_SLICE) return;
				if (++slices > Video->mb_size) return;
				if (code - FIRST_SLICE < reached / Video->mb_width) continue;
				// The following start code goes along: the vendor takes its zeros as
				// the end of the slice.
				Point(*Video->buffer, bytes.subspan(body, std::min(at + 4, bytes.size()) - body));
				plm_video_decode_slice(Video, code);
				reached = std::max(Video->macroblock_address, 0);
				if (reached >= Video->mb_size - 1) return;
			}
		}

		// Whether the planes hold what a shown picture is predicted from.
		bool Holds(const VideoClip::Shown &shown, uint32_t oldest) const {
			return RunEnd == shown.Reference + 1 && RunBegin <= Clip->References[oldest].Intra;
		}
	};

	VideoDecoder::VideoDecoder(std::shared_ptr<const VideoClip> clip) : Data(std::make_unique<State>()) {
		Data->Clip = std::move(clip);

		// The vendor wants its whole maximum header present, so a short one at the
		// very end of a stream is padded with zeros.
		std::array<uint8_t, 4 + SEQUENCE_HEADER_BYTES> header{};
		const VideoClip &opened = *Data->Clip;
		const std::span<uint8_t> present =
			std::span(header).first(std::min<size_t>(header.size(), opened.Video.Bytes - opened.Sequence));
		(void)opened.Read(opened.Video, opened.Sequence, std::as_writable_bytes(present));

		plm_buffer_t *buffer = plm_buffer_create_with_memory(header.data(), header.size(), 0);
		Data->Video = plm_video_create_with_buffer(buffer, 1);
	}

	VideoDecoder::~VideoDecoder() = default;

	DecodeStatus VideoDecoder::Decode(uint32_t frame, uint32_t pictureBudget) {
		State &state = *Data;
		const VideoClip &clip = *state.Clip;
		frame = std::min(frame, clip.Facts.FrameCount - 1);
		if (state.Ready && state.Current == frame) return DecodeStatus::Ready;
		state.Ready = false;

		const VideoClip::Shown &shown = clip.Frames[frame];
		const bool bidirectional = shown.Bytes != 0;
		// A bidirectional picture also needs the reference in front of it, which
		// may belong to the previous intra picture.
		const uint32_t oldest = bidirectional ? shown.Reference - 1 : shown.Reference;
		const uint32_t intra = clip.References[oldest].Intra;

		const bool ahead = state.RunEnd > shown.Reference + 1;
		const bool gap = state.RunEnd <= intra;
		if (ahead || gap || state.RunBegin > intra) state.RunBegin = state.RunEnd = intra;

		uint32_t spent = 0;
		const auto affordable = [&] { return spent == 0 || spent < pictureBudget; };
		while (!state.Holds(shown, oldest)) {
			if (!affordable()) return DecodeStatus::Partial;
			const VideoClip::Reference &reference = clip.References[state.RunEnd];
			state.DecodePicture(reference.Begin, reference.Bytes);
			++state.RunEnd;
			++spent;
		}
		if (bidirectional) {
			if (!affordable()) return DecodeStatus::Partial;
			state.DecodePicture(shown.Begin, shown.Bytes);
		} else {
			// The run ends on this picture, whether or not this call decoded it.
			state.Picture = state.Video->frame_backward;
		}
		state.Current = frame;
		state.Ready = true;
		return DecodeStatus::Ready;
	}

	bool VideoDecoder::CopyRgba(std::span<std::byte> pixels) const {
		const State &state = *Data;
		const VideoInfo &info = state.Clip->Facts;
		if (!state.Ready || pixels.size() != static_cast<size_t>(info.Width) * info.Height * 4) return false;

		const plm_frame_t &picture = state.Picture;
		std::byte *out = pixels.data();
		for (uint32_t row = 0; row < info.Height; ++row) {
			const uint8_t *luma = picture.y.data + static_cast<size_t>(row) * picture.y.width;
			const uint8_t *red = picture.cr.data + static_cast<size_t>(row / 2) * picture.cr.width;
			const uint8_t *blue = picture.cb.data + static_cast<size_t>(row / 2) * picture.cb.width;
			for (uint32_t column = 0; column < info.Width; ++column) {
				const int light = (luma[column] - 16) * LUMA_SCALE;
				const int cr = red[column / 2] - 128;
				const int cb = blue[column / 2] - 128;
				out[0] = Clamp(light + cr * RED_FROM_CR);
				out[1] = Clamp(light - cb * GREEN_FROM_CB - cr * GREEN_FROM_CR);
				out[2] = Clamp(light + cb * BLUE_FROM_CB);
				out[3] = std::byte{255};
				out += 4;
			}
		}
		return true;
	}

	uint64_t VideoDecoder::PicturesDecoded() const {
		return Data->Decoded;
	}
}

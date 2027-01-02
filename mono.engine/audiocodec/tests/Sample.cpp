#include <engine/audio/Sample.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.audio.sample")

using engine::audio::AudioFormat;
using engine::audio::SampleBuffer;

namespace {
	constexpr AudioFormat STEREO{.SampleRate = 48000, .Channels = 2};
	constexpr AudioFormat MONO{.SampleRate = 48000, .Channels = 1};

	SampleBuffer Of(AudioFormat format, const std::vector<float> &samples) {
		return SampleBuffer(format, samples);
	}

	// A buffer where every sample is the same, so a gain is checkable by eye.
	SampleBuffer Flat(AudioFormat format, size_t frames, float value) {
		std::vector<float> samples(frames * format.Channels, value);
		return SampleBuffer(format, samples);
	}
}

TEST_CASE("a buffer holds whole frames of a playable format", "[audio]") {
	CHECK(STEREO.IsValid());
	CHECK(MONO.IsValid());
	CHECK_FALSE(AudioFormat{.SampleRate = 0, .Channels = 2}.IsValid());
	CHECK_FALSE(AudioFormat{.SampleRate = 48000, .Channels = 0}.IsValid());
	// More channels than anything can place. Refused where a format is read
	// rather than where it is mixed.
	CHECK_FALSE(AudioFormat{.SampleRate = 48000, .Channels = 64}.IsValid());

	const SampleBuffer silent(STEREO, size_t{128});
	CHECK(silent.Frames() == 128);
	CHECK(silent.Data().size() == 256);
	CHECK(silent.Peak() == 0.0f);
	CHECK_FALSE(silent.Empty());
	CHECK(SampleBuffer(AudioFormat{.SampleRate = 1000, .Channels = 2}, size_t{500}).Seconds() == 0.5);

	// A partial frame is a channel count that does not match the data, and
	// carrying it would put a stride bug in the mixer. Truncating would
	// silently change the content's length, so it is refused.
	const SampleBuffer partial = Of(STEREO, {0.1f, 0.2f, 0.3f});
	CHECK(partial.Empty());
	CHECK(partial.Frames() == 0);

	SampleBuffer buffer = Of(STEREO, {1.0f, 2.0f, 3.0f, 4.0f});
	REQUIRE(buffer.Frames() == 2);
	REQUIRE(buffer.Frame(0).size() == 2);
	CHECK(buffer.Frame(0)[0] == 1.0f);
	CHECK(buffer.Frame(0)[1] == 2.0f);
	CHECK(buffer.Frame(1)[0] == 3.0f);
	// Past the end is empty rather than undefined: a mixer walking off a voice
	// is an ordinary bug and should not be a crash.
	CHECK(buffer.Frame(2).empty());
	CHECK(buffer.Frame(9999).empty());

	// Resizing keeps what was there and silences what is new; silencing keeps the length.
	buffer.Resize(4);
	CHECK(buffer.Frames() == 4);
	CHECK(buffer.Frame(1)[0] == 3.0f);
	CHECK(buffer.Frame(3)[0] == 0.0f);
	buffer.Silence();
	CHECK(buffer.Frames() == 4);
	CHECK(buffer.Peak() == 0.0f);
}

TEST_CASE("mixing sums frame for frame with a gain, up to the shorter buffer", "[audio]") {
	SampleBuffer into = Flat(STEREO, 4, 0.25f);
	CHECK(into.MixFrom(Flat(STEREO, 4, 0.5f)) == 4);
	for (const float sample : into.Data()) {
		CHECK(sample == 0.75f);
	}

	SampleBuffer gained(STEREO, size_t{4});
	gained.MixFrom(Flat(STEREO, 4, 1.0f), 0.5f);
	CHECK(gained.Data()[0] == 0.5f);

	// A bus summing a voice that ended mid-block is the ordinary case, not an
	// error, so it stops rather than reading past either side.
	SampleBuffer longer = Flat(STEREO, 8, 0.0f);
	CHECK(longer.MixFrom(Flat(STEREO, 3, 1.0f)) == 3);
	CHECK(longer.Frame(2)[0] == 1.0f);
	CHECK(longer.Frame(3)[0] == 0.0f);

	// Across formats it is a no-op rather than a resample: resampling is a
	// quality decision and does not belong in a sum on a thread with a deadline.
	SampleBuffer silent = Flat(STEREO, 4, 0.0f);
	CHECK(silent.MixFrom(Flat(MONO, 4, 1.0f)) == 0);
	CHECK(silent.MixFrom(Flat(AudioFormat{.SampleRate = 44100, .Channels = 2}, 4, 1.0f)) == 0);
	CHECK(silent.Peak() == 0.0f);

	// Exceeding the nominal ±1.0 inside the graph is legal. A mixer sums, and
	// clamping at every stage would lose headroom; the clamp happens once, at
	// the device.
	SampleBuffer loud = Flat(STEREO, 4, 0.9f);
	loud.MixFrom(Flat(STEREO, 4, 0.9f));
	CHECK(loud.Peak() > 1.0f);
}

TEST_CASE("conversion resamples by rounded frame count and maps channels", "[audio]") {
	const SampleBuffer same = Flat(STEREO, 16, 0.5f).ConvertTo(STEREO);
	CHECK(same.Frames() == 16);
	CHECK(same.Peak() == 0.5f);

	const SampleBuffer down =
		Flat(STEREO, 100, 1.0f).ConvertTo(AudioFormat{.SampleRate = 24000, .Channels = 2});
	CHECK(down.Frames() == 50);
	CHECK(down.Format().SampleRate == 24000);
	// A flat signal stays flat whatever the ratio; an interpolator that got
	// its indexing wrong would show up here as ringing at the ends.
	CHECK(down.Peak() == 1.0f);
	CHECK(Flat(MONO, 50, 1.0f).ConvertTo(AudioFormat{.SampleRate = 96000, .Channels = 1}).Frames() == 100);
	// Rounded rather than truncated. On a short sound the dropped frame is an
	// audible click at the end of every playback.
	CHECK(
		Flat(MONO, 3, 1.0f).ConvertTo(AudioFormat{.SampleRate = 48000 * 3 / 2, .Channels = 1}).Frames() == 5
	);

	const SampleBuffer stereo = Flat(MONO, 4, 0.5f).ConvertTo(STEREO);
	REQUIRE(stereo.Frames() == 4);
	CHECK(stereo.Frame(0)[0] == 0.5f);
	CHECK(stereo.Frame(0)[1] == 0.5f);
	// Stereo down to mono takes the first channel: the naive answer, stated
	// plainly rather than a matrix nobody configured.
	const SampleBuffer mono = Of(STEREO, {1.0f, -1.0f, 1.0f, -1.0f}).ConvertTo(MONO);
	REQUIRE(mono.Frames() == 2);
	CHECK(mono.Frame(0)[0] == 1.0f);

	const SampleBuffer converted = SampleBuffer(STEREO, size_t{0}).ConvertTo(MONO);
	CHECK(converted.Frames() == 0);
	CHECK(converted.Format() == MONO);
	CHECK(Flat(STEREO, 4, 1.0f).ConvertTo(AudioFormat{.SampleRate = 0, .Channels = 2}).Empty());
	CHECK(Flat(STEREO, 4, 1.0f).ConvertTo(AudioFormat{.SampleRate = 48000, .Channels = 0}).Empty());

	// A buffer that claims one sample a second asks for 48000 times its size. The
	// result is refused rather than allocated.
	const AudioFormat slow{.SampleRate = 1, .Channels = 1};
	CHECK(Flat(slow, 4096, 1.0f).ConvertTo(STEREO).Empty());
	CHECK(Flat(slow, 2, 1.0f).ConvertTo(STEREO).Frames() == 96000);
}

TEST_CASE("conversion is deterministic", "[audio]") {
	// Two runs of one conversion produce identical samples. A resampler that
	// accumulated a running position in float would drift, and the drift shows
	// up as content that hashes differently between two loads of one file.
	std::vector<float> ramp(1000);
	for (size_t index = 0; index < ramp.size(); ++index) {
		ramp[index] = std::sin(static_cast<float>(index) * 0.01f);
	}
	const SampleBuffer source = Of(MONO, ramp);
	const AudioFormat target{.SampleRate = 44100, .Channels = 2};

	const SampleBuffer first = source.ConvertTo(target);
	const SampleBuffer second = source.ConvertTo(target);

	REQUIRE(first.Frames() == second.Frames());
	for (size_t index = 0; index < first.Data().size(); ++index) {
		REQUIRE(first.Data()[index] == second.Data()[index]);
	}
}

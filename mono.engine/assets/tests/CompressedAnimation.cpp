#include <engine/assets/AnimationPose.hpp>
#include <engine/assets/CompressedAnimation.hpp>
#include <engine/assets/LocomotionSet.hpp>
#include <engine/core/Random.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.assets.compressed-animation")

namespace {
	using namespace engine;
	using assets::CompressedAnimation;

	std::vector<std::byte> BytesOf(const CompressedAnimation &packed) {
		core::ByteWriter writer;
		REQUIRE(packed.Write(writer));
		return writer.TakeBytes();
	}

	size_t SizeOf(const assets::AnimationData &clip) {
		core::ByteWriter writer;
		REQUIRE(assets::Animation::Write(writer, clip));
		return writer.Size();
	}

	bool Reads(std::span<const std::byte> bytes, assets::AnimationData &out) {
		core::ByteReader reader(bytes);
		return assets::Animation::Read(reader, out) && reader.AtEnd();
	}

	// Times nobody chose the format's frames around.
	std::vector<float> OddTimes(float duration) {
		std::vector<float> times;
		for (uint32_t index = 0; index < 97; index++)
			times.push_back(core::Random::Range(index, 11, 0.0f, duration));
		return times;
	}
}

TEST_CASE(
	"compression keeps every joint inside its bound, on frames and between them", "[assets][animation]"
) {
	const std::vector<assets::MeshJoint> rig = assets::LocomotionRig();
	const std::vector<assets::LocomotionClip> clips = assets::MakeLocomotionSet();
	for (const float bound : {0.05f, 0.01f, 0.002f}) {
		size_t before = 0, after = 0;
		float worst = 0.0f;
		// Idle, two gaits, a turn, a start and a stop: every kind of clip once.
		for (const std::string_view name :
			 {"Idle", "WalkLeft", "Run", "JogSpinLeft", "RunStartAbout", "JogStopRight"}) {
			const auto found = std::ranges::find(clips, name, &assets::LocomotionClip::Name);
			REQUIRE(found != clips.end());
			const assets::AnimationData &clip = found->Clip;
			CAPTURE(bound, found->Name);
			assets::CompressionSettings settings;
			settings.MaximumError = bound;
			CompressedAnimation packed;
			std::string error;
			float claimed = 0.0f;
			REQUIRE(assets::CompressAnimation(rig, clip, settings, packed, error, &claimed));
			CHECK(claimed <= bound);
			const float measured =
				assets::CompressionError(rig, clip, packed, settings.ShellDistance, OddTimes(clip.Duration));
			// Where a source key and a stored frame both bend the path the worst
			// point can sit just beside a measured one.
			CHECK(measured <= bound * 1.05f);
			worst = std::max(worst, measured);
			before += SizeOf(clip);
			after += BytesOf(packed).size();
			CHECK(packed.Markers.size() == clip.Markers.size());
			for (size_t curve = 0; curve < clip.Curves.size(); curve++)
				for (const float time : OddTimes(clip.Duration))
					CHECK(
						std::abs(
							assets::SampleCurve(clip.Curves[curve], time) -
							assets::SampleCurve(packed.Curves[curve], time)
						) <= 0.0011f
					);
		}
		INFO("bound " << bound << ": " << before << " bytes to " << after << ", worst " << worst);
		CHECK(after * (bound > 0.005f ? 8 : 5) < before);
	}
}

TEST_CASE("any time of a compressed clip reads the same alone, in order or expanded", "[assets][animation]") {
	const std::vector<assets::MeshJoint> rig = assets::LocomotionRig();
	const std::vector<assets::LocomotionClip> clips = assets::MakeLocomotionSet();
	const auto run = std::ranges::find(clips, "RunCutLeft", &assets::LocomotionClip::Name);
	REQUIRE(run != clips.end());
	CompressedAnimation packed, again;
	std::string error;
	REQUIRE(assets::CompressAnimation(rig, run->Clip, {}, packed, error));
	REQUIRE(assets::CompressAnimation(rig, run->Clip, {}, again, error));
	const std::vector<std::byte> bytes = BytesOf(packed);
	CHECK(bytes == BytesOf(again));

	// Backwards and forwards through the same reader, then through the expanded
	// keys an ordinary reader gets.
	assets::AnimationData expanded;
	REQUIRE(Reads(bytes, expanded));
	assets::PlayableClip playable;
	core::ByteReader reader(bytes);
	REQUIRE(assets::PlayableClip::Read(reader, playable));
	CHECK(playable.Compressed());
	CHECK(playable.Duration() == run->Clip.Duration);
	std::vector<core::CFrame> forward;
	for (int step = 0; step <= 200; step++)
		forward.push_back(packed.Sample(3, run->Clip.Duration * float(step) / 200.0f));
	for (int step = 200; step >= 0; step--) {
		const float time = run->Clip.Duration * float(step) / 200.0f;
		const core::CFrame back = packed.Sample(3, time);
		CHECK(back.Position == forward[size_t(step)].Position);
		CHECK(back.QuaternionW == forward[size_t(step)].QuaternionW);
		core::CFrame played;
		REQUIRE(playable.SampleJoint(3, time, played));
		CHECK(played.QuaternionX == back.QuaternionX);
		const assets::AnimationChannel *channel = assets::ChannelOf(expanded, 3);
		REQUIRE(channel != nullptr);
		CHECK((assets::SampleChannel(*channel, time).Position - back.Position).Magnitude() < 1e-4f);
		CHECK(assets::SampleChannel(*channel, time).AngleBetween(back) < 2e-3f);
	}
	CHECK(packed.Sample(0, -5.0f).Position == packed.Sample(0, 0.0f).Position);
	CHECK(packed.Sample(0, NAN).Position == packed.Sample(0, 0.0f).Position);
	CHECK(packed.Sample(0, 1e9f).Position == packed.Sample(0, run->Clip.Duration).Position);
	core::CFrame untouched;
	CHECK_FALSE(playable.SampleJoint(200, 0.0f, untouched));

	// Cuts and changed bytes return without a fault.
	assets::AnimationData out;
	for (size_t size = 0; size < bytes.size(); size += size < 1200 ? 1 : 13)
		REQUIRE_FALSE(Reads(std::span(bytes).first(size), out));
	for (uint32_t damage = 0; damage < 1500; damage++) {
		std::vector<std::byte> broken = bytes;
		const size_t reach = damage % 2 == 0 ? 900 : bytes.size();
		broken[core::Random::Bits(damage, 3) % reach] ^=
			static_cast<std::byte>(1 + core::Random::Bits(damage, 4) % 255);
		if (Reads(broken, out)) CHECK(out.IsValid());
	}

	// The two readers judge the same bytes alike. These have whole counts and
	// finite numbers, and a clip neither may play: turns whose squares pass a
	// float, and a length far past the last frame's.
	const auto with = [&](size_t at, std::initializer_list<float> values) {
		std::vector<std::byte> lying = bytes;
		for (const float value : values) {
			std::memcpy(lying.data() + at, &value, sizeof(value));
			at += sizeof(value);
		}
		return lying;
	};
	constexpr size_t LENGTH = 6, FIRST_TURN = 25;
	const float later = run->Clip.Duration;
	for (const std::vector<std::byte> &lying :
		 {with(FIRST_TURN, {1e30f, 0.0f}), with(FIRST_TURN, {0.0f, 1e30f}), with(LENGTH, {later * 1e12f})}) {
		core::ByteReader whole(lying);
		assets::PlayableClip played;
		CHECK_FALSE(assets::PlayableClip::Read(whole, played));
		CHECK_FALSE(Reads(lying, out));
	}
}

TEST_CASE("compression refuses what it cannot promise and holds what does not move", "[assets][animation]") {
	std::vector<assets::MeshJoint> rig(2);
	rig[1].Parent = 0;
	rig[1].Rest = core::CFrame(core::Vector3{0, 1, 0});
	assets::AnimationData still;
	still.Duration = 100.0f;
	const core::CFrame held(core::Vector3{1, 2, 3}, glm::angleAxis(3.1f, glm::vec3(0, 1, 0)));
	still.Channels = {{0, {{0.0f, held}}}, {1, {{0.0f, held}, {100.0f, held}}}};
	CompressedAnimation packed;
	std::string error;
	REQUIRE(assets::CompressAnimation(rig, still, {}, packed, error));
	// Nothing moves, so three thousand frames take no bits at all.
	CHECK(BytesOf(packed).size() < 200);
	CHECK(packed.Sample(1, 50.0f).FuzzyEq(held, 1e-3f));
	CHECK(packed.Expand().Channels[1].Keys.size() == 1);

	// A half turn within one 240th of a second cannot be followed by any rate tried.
	assets::AnimationData sudden;
	sudden.Duration = 1.0f;
	sudden.Channels = {
		{0,
		 {{0.0f, {}},
		  {0.5f, {}},
		  {0.5005f, core::CFrame({5, 0, 0}, glm::angleAxis(3.0f, glm::vec3(0, 1, 0)))}}}
	};
	const uint32_t kept = packed.FrameCount();
	CHECK_FALSE(assets::CompressAnimation(rig, sudden, {}, packed, error));
	CHECK(error.find("too fast") != std::string::npos);
	CHECK(packed.FrameCount() == kept);

	const auto refused = [&](std::span<const assets::MeshJoint> joints,
							 assets::CompressionSettings settings) {
		return !assets::CompressAnimation(joints, still, settings, packed, error);
	};
	CHECK(refused({}, {}));
	CHECK(refused(std::span(rig).first(1), {}));
	CHECK(refused(rig, {0.0f, 0.5f, 30.0f}));
	CHECK(refused(rig, {std::numeric_limits<float>::quiet_NaN(), 0.5f, 30.0f}));
	CHECK(refused(rig, {0.01f, -1.0f, 30.0f}));
	CHECK(refused(rig, {0.01f, 0.5f, 1e9f}));
}

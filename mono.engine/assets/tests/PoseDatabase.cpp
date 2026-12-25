#include <engine/assets/AnimationPose.hpp>
#include <engine/assets/LocomotionSet.hpp>
#include <engine/assets/PoseDatabase.hpp>
#include <engine/core/Random.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.assets.pose-database")

namespace {
	using namespace engine;
	using assets::PoseDatabase;

	struct Library {
		std::vector<assets::MeshJoint> Rig = assets::LocomotionRig();
		std::vector<assets::LocomotionClip> Clips = assets::MakeLocomotionSet();

		std::vector<assets::PoseDatabaseSource> Sources() const {
			std::vector<assets::PoseDatabaseSource> sources;
			for (const assets::LocomotionClip &clip : Clips)
				sources.push_back({clip.Name, &clip.Clip, clip.Looped});
			return sources;
		}

		PoseDatabase Built(const assets::PoseDatabaseSettings &settings = {}) const {
			PoseDatabase database;
			std::string error;
			INFO(error);
			REQUIRE(assets::BuildPoseDatabase(Rig, Sources(), settings, database, error));
			return database;
		}
	};

	std::vector<std::byte> BytesOf(const PoseDatabase &database) {
		core::ByteWriter writer;
		REQUIRE(database.Write(writer));
		return writer.TakeBytes();
	}

	bool Reads(std::span<const std::byte> bytes) {
		core::ByteReader reader(bytes);
		PoseDatabase out;
		return PoseDatabase::Read(reader, out) && reader.AtEnd();
	}
}

TEST_CASE("the locomotion set is valid, repeatable and never drags a planted foot", "[assets][animation]") {
	const Library library;
	REQUIRE(assets::ValidRig(library.Rig));
	const std::vector<assets::LocomotionClip> again = assets::MakeLocomotionSet();
	REQUIRE(again.size() == library.Clips.size());

	float worst = 0.0f, planted = 0.0f, longest = 0.0f, seam = 0.0f, low = 0.0f;
	std::vector<core::CFrame> offsets(library.Rig.size()), placed(library.Rig.size());
	for (size_t index = 0; index < library.Clips.size(); index++) {
		const assets::LocomotionClip &clip = library.Clips[index];
		CAPTURE(clip.Name);
		REQUIRE(clip.Clip.IsValid());
		core::ByteWriter first, second;
		REQUIRE(assets::Animation::Write(first, clip.Clip));
		REQUIRE(assets::Animation::Write(second, again[index].Clip));
		CHECK(std::ranges::equal(first.Bytes(), second.Bytes()));

		// Sampled between keys, because that is where a game reads it.
		for (const auto &[foot, curve] :
			 {std::pair{"LeftFoot", assets::LEFT_CONTACT_CURVE},
			  std::pair{"RightFoot", assets::RIGHT_CONTACT_CURVE}}) {
			const uint16_t joint = assets::JointNamed(library.Rig, foot);
			const assets::AnimationCurve *contact = assets::CurveOf(clip.Clip, curve);
			REQUIRE(contact != nullptr);
			core::Vector3 landed;
			bool held = false;
			for (float time = 0.0f; time <= clip.Clip.Duration; time += 1.0f / 240.0f) {
				assets::SampleOffsets(clip.Clip, time, offsets);
				assets::PlaceJoints(library.Rig, offsets, placed);
				const core::Vector3 ball = placed[joint].PointToWorldSpace(assets::LOCOMOTION_FOOT_BALL);
				low = std::min(low, ball.Y);
				const bool down = assets::SampleCurve(*contact, time) > 0.0f;
				if (down && held) {
					worst = std::max(worst, (ball - landed).Magnitude());
					planted += 1.0f / 240.0f;
				} else {
					landed = ball;
				}
				held = down;
			}
		}

		// A loop meets itself: every joint but the root ends where it began.
		if (clip.Looped)
			for (const assets::AnimationChannel &channel : clip.Clip.Channels) {
				if (channel.Joint == 0) continue;
				const core::CFrame &a = channel.Keys.front().Transform, &b = channel.Keys.back().Transform;
				seam = std::max(seam, std::max((a.Position - b.Position).Magnitude(), a.AngleBetween(b)));
			}
		for (const assets::AnimationChannel &channel : clip.Clip.Channels)
			for (size_t key = 1; key < channel.Keys.size(); key++)
				longest = std::max(
					longest, channel.Keys[key].Transform.AngleBetween(channel.Keys[key - 1].Transform)
				);
	}
	INFO(
		"worst planted travel " << worst << " metres over " << planted << " s, seam " << seam
								<< ", largest key step " << longest << " rad"
	);
	CHECK(planted > 10.0f);
	// Linear motion between keys is the only slip there is.
	CHECK(worst < 0.03f);
	CHECK(low > -3.03f);
	CHECK(seam < 1e-3f);
	// No joint flips: the fastest is a shin in a sprint.
	CHECK(longest < 1.0f);
}

TEST_CASE("a pose search returns what reading every row returns", "[assets][animation]") {
	const Library library;
	const PoseDatabase database = library.Built();
	REQUIRE(database.Clips().size() == library.Clips.size());
	uint32_t drawn = 0;
	uint64_t compared = 0, every = 0;
	uint32_t chosen = 0;
	constexpr int QUERIES = 3000;
	for (int query = 0; query < QUERIES; query++) {
		const auto between = [&](float low, float high) {
			return core::Random::Range(drawn++, 0x6d6f74, low, high);
		};
		const uint32_t frame = std::min(
			static_cast<uint32_t>(between(0.0f, float(database.FrameCount()))), database.FrameCount() - 1
		);
		assets::PoseTrajectory headed;
		const float heading = between(-3.2f, 3.2f), speed = between(0.0f, 20.0f), turn = between(-4.0f, 4.0f);
		for (size_t point = 0; point < 3; point++) {
			const float ahead = database.Settings().Horizon[point];
			headed.Position[point] = {
				-std::sin(heading) * speed * ahead, 0.0f, -std::cos(heading) * speed * ahead
			};
			headed.Facing[point] = {-std::sin(turn * ahead), 0.0f, -std::cos(turn * ahead)};
		}
		PoseDatabase::Row row = database.Query(frame, headed);
		// Some rows are nothing like any pose, which is where a loose bound would show.
		if (query % 4 == 0)
			for (float &value : row)
				value += between(-3.0f, 3.0f);
		const uint32_t first = query % 3 == 0 ? frame - std::min(frame, 6u) : 0;
		const uint32_t last = query % 3 == 0 ? frame + 6 : 0;
		assets::PoseMatch seed;
		if (query % 2 == 0) seed = {frame, database.CostOf(row, frame), 0};
		const assets::PoseMatch fast = database.Search(row, seed, first, last);
		const assets::PoseMatch slow = database.SearchEveryRow(row, seed, first, last);
		REQUIRE(fast.Frame == slow.Frame);
		REQUIRE(fast.Cost == slow.Cost);
		REQUIRE((fast.Frame == seed.Frame || database.Searchable(fast.Frame)));
		REQUIRE((first == last || fast.Frame == seed.Frame || fast.Frame < first || fast.Frame >= last));
		compared += fast.Compared;
		every += slow.Compared;
		chosen += fast.Frame != seed.Frame;
	}
	INFO("compared " << compared << " of " << every << " rows, moved " << chosen << " times");
	CHECK(chosen > QUERIES / 2);
	CHECK(compared * 2 < every);

	// A frame asked for exactly is found exactly, and ties go to the first.
	for (uint32_t frame = 0; frame < database.FrameCount(); frame += 37) {
		if (!database.Searchable(frame)) continue;
		const assets::PoseMatch self = database.Search(database.FrameRow(frame));
		CHECK(self.Cost == 0.0f);
		CHECK(self.Frame <= frame);
	}
}

TEST_CASE("asking to run, walk or turn finds the clips that do", "[assets][animation]") {
	const PoseDatabase database = Library().Built();
	const uint32_t idle = database.ClipNamed("Idle");
	REQUIRE(idle != assets::PoseMatch::NONE);
	const auto asked = [&](const char *from, float at, core::Vector3 velocity, float turn) {
		assets::PoseTrajectory headed;
		for (size_t point = 0; point < 3; point++) {
			const float ahead = database.Settings().Horizon[point];
			headed.Position[point] = velocity * ahead;
			headed.Facing[point] = {-std::sin(turn * ahead), 0.0f, -std::cos(turn * ahead)};
		}
		const uint32_t frame = database.FrameAt(database.ClipNamed(from), at);
		const assets::PoseMatch found = database.Search(database.Query(frame, headed));
		return database.Clips()[database.ClipOf(found.Frame)].Name;
	};
	CHECK(asked("Idle", 1.0f, {}, 0.0f) == "Idle");
	CHECK(asked("Run", 0.1f, {0, 0, -16}, 0.0f).starts_with("Run"));
	CHECK(asked("Walk", 0.2f, {0, 0, -5}, 0.0f).starts_with("Walk"));
	CHECK(asked("Jog", 0.2f, {-10, 0, 0}, 0.0f).ends_with("Left"));
	CHECK(asked("Jog", 0.2f, {0, 0, 10}, 0.0f).ends_with("Back"));
	CHECK(asked("Run", 0.1f, {}, 0.0f).find("Stop") != std::string::npos);
	CHECK(asked("Idle", 1.0f, {}, 2.0f) == "PivotLeft");
	CHECK(asked("Idle", 1.0f, {0, 0, -8}, 0.0f).find("Start") != std::string::npos);

	// Times and frames name each other, and a loop's end is its start.
	const uint32_t run = database.ClipNamed("Run");
	const assets::PoseDatabaseClip &clip = database.Clips()[run];
	for (uint32_t frame = 0; frame < clip.FrameCount; frame++)
		CHECK(database.FrameAt(run, database.TimeOf(clip.FirstFrame + frame)) == clip.FirstFrame + frame);
	CHECK(database.FrameAt(run, clip.Duration) == clip.FirstFrame);
	CHECK(database.FrameAt(run, NAN) == clip.FirstFrame);
}

TEST_CASE("a pose database bakes to the same bytes and refuses damaged ones", "[assets][animation]") {
	const Library library;
	const std::vector<std::byte> bytes = BytesOf(library.Built());
	CHECK(bytes == BytesOf(library.Built()));

	core::ByteReader reader(bytes);
	PoseDatabase read;
	REQUIRE(PoseDatabase::Read(reader, read));
	CHECK(reader.AtEnd());
	CHECK(BytesOf(read) == bytes);
	const PoseDatabase original = library.Built();
	CHECK(std::ranges::equal(read.Clips(), original.Clips()));

	// Every cut through a small library, and a changed byte anywhere in it.
	const std::vector<assets::PoseDatabaseSource> sources = library.Sources();
	PoseDatabase small;
	std::string error;
	REQUIRE(assets::BuildPoseDatabase(library.Rig, std::span(sources).subspan(1, 2), {}, small, error));
	const std::vector<std::byte> few = BytesOf(small);
	REQUIRE(Reads(few));
	for (size_t size = 0; size < few.size(); size++)
		REQUIRE_FALSE(Reads(std::span(few).first(size)));
	for (uint32_t damage = 0; damage < 4000; damage++) {
		std::vector<std::byte> broken = few;
		// Half of it in the header and clip table, where the counts are.
		const size_t reach = damage % 2 == 0 ? 450 : few.size();
		broken[core::Random::Bits(damage, 7) % reach] ^=
			static_cast<std::byte>(1 + core::Random::Bits(damage, 8) % 255);
		(void)Reads(broken);
	}

	// A clip's frames and its length say one thing, or a time inside the clip
	// has no frame: here a length no frame number can count.
	const std::string &shortest = sources[1].Name;
	std::string haystack(reinterpret_cast<const char *>(few.data()), few.size());
	const size_t length = haystack.find(shortest) + shortest.size() + sizeof(uint32_t);
	REQUIRE(length < few.size());
	for (const float claimed : {std::numeric_limits<float>::max(), sources[1].Clip->Duration * 2.0f, 1e-9f}) {
		std::vector<std::byte> lying = few;
		std::memcpy(lying.data() + length, &claimed, sizeof(claimed));
		CHECK_FALSE(Reads(lying));
	}

	PoseDatabase kept = read;
	const auto refused = [&](const std::vector<assets::MeshJoint> &rig,
							 std::span<const assets::PoseDatabaseSource> clips,
							 const assets::PoseDatabaseSettings &settings,
							 std::string_view about) {
		error.clear();
		CHECK_FALSE(assets::BuildPoseDatabase(rig, clips, settings, kept, error));
		INFO(error);
		CHECK(error.find(about) != std::string::npos);
		CHECK(kept.FrameCount() == read.FrameCount());
	};
	refused(library.Rig, {}, {}, "1 to 4096");
	refused({}, sources, {}, "rig");
	refused({library.Rig.begin(), library.Rig.begin() + 14}, sources, {}, "LeftFoot");
	std::vector<assets::PoseDatabaseSource> twice{sources[0], sources[0]};
	refused(library.Rig, twice, {}, "distinct");
	// Stepping a second ahead of so short a loop goes round it a hundred
	// thousand times, and of the second one more often than an int can count.
	for (const float duration : {1e-5f, 1e-12f}) {
		assets::AnimationData blink;
		blink.Duration = duration;
		blink.Channels = {{0, {{0.0f, {}}}}};
		REQUIRE(blink.IsValid());
		const std::vector<assets::PoseDatabaseSource> loop{{"Blink", &blink, true}};
		refused(library.Rig, loop, {}, "Blink loops in less than one sample");
	}
	assets::PoseDatabaseSettings settings;
	settings.Horizon = {0.4f, 0.2f, 0.6f};
	refused(library.Rig, sources, settings, "settings");
	settings = {};
	settings.SampleRate = NAN;
	refused(library.Rig, sources, settings, "settings");
}

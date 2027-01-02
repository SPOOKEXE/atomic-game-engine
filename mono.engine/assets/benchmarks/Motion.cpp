// What a motion matched character costs: finding its next frame, and reading a
// pose back out of a compressed clip.

#include <engine/assets/AnimationPose.hpp>
#include <engine/assets/CompressedAnimation.hpp>
#include <engine/assets/LocomotionSet.hpp>
#include <engine/assets/PoseDatabase.hpp>
#include <engine/core/Random.hpp>
#include <engine/testing/Bench.hpp>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.assets.bench.motion")

namespace {
	using namespace engine;

	constexpr size_t QUERIES = 2000;
	constexpr size_t READS = 20000;

	struct Library {
		std::vector<assets::MeshJoint> Rig = assets::LocomotionRig();
		std::vector<assets::LocomotionClip> Clips = assets::MakeLocomotionSet();
	};

	const Library &Shared() {
		static const Library library;
		return library;
	}

	// The built-in clips sampled at `rate`, and queries a moving character makes:
	// the pose it is in, headed somewhere it could turn to.
	struct Searched {
		assets::PoseDatabase Database;
		std::vector<assets::PoseDatabase::Row> Queries;
		std::vector<assets::PoseMatch> Seeds;

		explicit Searched(float rate) {
			std::vector<assets::PoseDatabaseSource> sources;
			for (const assets::LocomotionClip &clip : Shared().Clips)
				sources.push_back({clip.Name, &clip.Clip, clip.Looped});
			assets::PoseDatabaseSettings settings;
			settings.SampleRate = rate;
			std::string error;
			if (!assets::BuildPoseDatabase(Shared().Rig, sources, settings, Database, error))
				std::fprintf(stderr, "motion bench: %s\n", error.c_str());
			uint64_t compared = 0;
			for (uint32_t query = 0; query < QUERIES; query++) {
				const uint32_t frame = core::Random::Bits(query, 1) % Database.FrameCount();
				const float heading = core::Random::Range(query, 2, -3.14f, 3.14f);
				const float speed = core::Random::Range(query, 3, 0.0f, 16.0f);
				const float turn = core::Random::Range(query, 4, -3.0f, 3.0f);
				assets::PoseTrajectory headed;
				for (size_t point = 0; point < headed.Position.size(); point++) {
					const float ahead = settings.Horizon[point];
					headed.Position[point] =
						core::Vector3{-std::sin(heading), 0.0f, -std::cos(heading)} * (speed * ahead);
					headed.Facing[point] = {-std::sin(turn * ahead), 0.0f, -std::cos(turn * ahead)};
				}
				Queries.push_back(Database.Query(frame, headed));
				Seeds.push_back({frame, Database.CostOf(Queries.back(), frame), 0});
				compared += Database.Search(Queries.back(), Seeds.back()).Compared;
			}
			std::fprintf(
				stderr,
				"motion bench: %u frames at %.0f a second, %.0f rows compared per search\n",
				Database.FrameCount(),
				static_cast<double>(rate),
				static_cast<double>(compared) / static_cast<double>(QUERIES)
			);
		}
	};

	const Searched &Ordinary() {
		static const Searched searched(30.0f);
		return searched;
	}

	const Searched &Dense() {
		static const Searched searched(240.0f);
		return searched;
	}

	void SearchAll(const Searched &searched) {
		uint32_t total = 0;
		for (size_t query = 0; query < QUERIES; query++)
			total += searched.Database.Search(searched.Queries[query], searched.Seeds[query]).Frame;
		testing::Consume(total);
	}

	// One clip in both forms.
	struct Forms {
		assets::PlayableClip Keys, Packed;

		Forms() {
			const assets::AnimationData *run = nullptr;
			size_t before = 0, after = 0;
			for (const assets::LocomotionClip &clip : Shared().Clips) {
				assets::CompressedAnimation packed;
				std::string error;
				core::ByteWriter raw, small;
				if (!assets::CompressAnimation(Shared().Rig, clip.Clip, {}, packed, error) ||
					!assets::Animation::Write(raw, clip.Clip) || !packed.Write(small))
					std::fprintf(stderr, "motion bench: %s: %s\n", clip.Name.c_str(), error.c_str());
				before += raw.Size();
				after += small.Size();
				if (clip.Name == "RunCutLeft") {
					run = &clip.Clip;
					Packed = assets::PlayableClip(std::move(packed));
				}
			}
			Keys = assets::PlayableClip(*run);
			std::fprintf(
				stderr, "motion bench: %zu clip bytes compress to %zu at 0.01 metres\n", before, after
			);
		}
	};

	void ReadAll(bool packed) {
		static const Forms forms;
		const assets::PlayableClip &clip = packed ? forms.Packed : forms.Keys;
		float total = 0.0f;
		for (uint32_t read = 0; read < READS; read++) {
			core::CFrame offset;
			clip.SampleJoint(
				static_cast<uint16_t>(read % 18), clip.Duration() * core::Random::Float(read, 9), offset
			);
			total += offset.QuaternionX;
		}
		testing::Consume(total);
	}
}

BENCH("pose search, built-in locomotion set", QUERIES) {
	SearchAll(Ordinary());
}

BENCH("pose search, the same clips sampled eight times as often", QUERIES) {
	SearchAll(Dense());
}

BENCH("pose search reading every row", QUERIES) {
	const Searched &searched = Ordinary();
	uint32_t total = 0;
	for (size_t query = 0; query < QUERIES; query++)
		total += searched.Database.SearchEveryRow(searched.Queries[query], searched.Seeds[query]).Frame;
	testing::Consume(total);
}

BENCH("read one joint from keys", READS) {
	ReadAll(false);
}

BENCH("read one joint from a compressed clip", READS) {
	ReadAll(true);
}

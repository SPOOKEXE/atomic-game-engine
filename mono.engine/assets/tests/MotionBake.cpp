// The quick bakes against slow ones: clip compression and pose libraries worked
// out here the plain way, reading every joint of every clip each time it is
// wanted, must give the same bytes, on one lane and on several.

#include <engine/assets/AnimationPose.hpp>
#include <engine/assets/CompressedAnimation.hpp>
#include <engine/assets/LocomotionSet.hpp>
#include <engine/assets/PoseDatabase.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <set>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.assets.motion-bake")
TEST_DEPENDS("engine.assets.compressed-animation")
TEST_DEPENDS("engine.assets.pose-database")

namespace motion_bake_test {
	using namespace engine;
	using core::CFrame;
	using core::Vector3;

	constexpr int MOST_BITS = assets::CompressedAnimation::MAXIMUM_BITS;
	// The `Left` of a channel that leaves no number of its turn out: past all seven
	// axes, since 4 is the move along X here. The file says 4.
	constexpr size_t KEEPS_ALL = 7;
	constexpr uint8_t STORED_KEEPS_ALL = 4;

	uint32_t Quantise(float value, float low, float span, int bits) {
		if (span <= 0.0f || bits == 0) return 0;
		const float most = static_cast<float>((1u << bits) - 1u);
		return static_cast<uint32_t>(std::clamp((value - low) / span, 0.0f, 1.0f) * most + 0.5f);
	}

	float Restore(uint32_t stored, float low, float span, int bits) {
		if (bits == 0) return low + span * 0.5f;
		return low + span * (static_cast<float>(stored) / static_cast<float>((1u << bits) - 1u));
	}

	// Seven numbers a frame: the turn, then the move.
	std::array<float, 7> NumbersOf(const CFrame &frame) {
		return {
			frame.QuaternionX,
			frame.QuaternionY,
			frame.QuaternionZ,
			frame.QuaternionW,
			frame.Position.X,
			frame.Position.Y,
			frame.Position.Z
		};
	}

	CFrame FrameOf(std::array<float, 7> numbers, size_t left) {
		if (left < 4) {
			float square = 0.0f;
			for (size_t axis = 0; axis < 4; axis++)
				if (axis != left) square += numbers[axis] * numbers[axis];
			numbers[left] = std::sqrt(std::max(0.0f, 1.0f - square));
		}
		const float length = std::sqrt(
			numbers[0] * numbers[0] + numbers[1] * numbers[1] + numbers[2] * numbers[2] +
			numbers[3] * numbers[3]
		);
		CFrame frame(Vector3{numbers[4], numbers[5], numbers[6]});
		if (!(length > 1e-6f)) return frame;
		frame.QuaternionX = numbers[0] / length;
		frame.QuaternionY = numbers[1] / length;
		frame.QuaternionZ = numbers[2] / length;
		frame.QuaternionW = numbers[3] / length;
		return frame;
	}

	// One channel sampled at one rate.
	struct Channel {
		uint16_t Joint = 0;
		size_t Left = KEEPS_ALL;
		std::array<float, 7> Low{}, Span{};
		std::vector<CFrame> Samples;
		std::array<float, static_cast<size_t>(MOST_BITS) + 1> TurnPrice{}, MovePrice{};
		int TurnBits = MOST_BITS, MoveBits = MOST_BITS;

		int BitsOf(size_t axis) const {
			return axis < 4 ? TurnBits : MoveBits;
		}

		CFrame Through(uint32_t frame) const {
			std::array<float, 7> numbers = NumbersOf(Samples[frame]);
			for (size_t axis = 0; axis < 7; axis++)
				if (axis != Left)
					numbers[axis] = Restore(
						Quantise(numbers[axis], Low[axis], Span[axis], BitsOf(axis)),
						Low[axis],
						Span[axis],
						BitsOf(axis)
					);
			return FrameOf(numbers, Left);
		}
	};

	// A clip compressed the slow way: every price worked out in full, and the whole
	// rig placed twice at every moment for every share tried.
	struct SlowCompression {
		const std::vector<assets::MeshJoint> &Rig;
		const assets::AnimationData &Clip;
		assets::CompressionSettings How;
		uint32_t Frames = 0;
		float Step = 0.0f;
		std::vector<Channel> Channels;
		std::vector<float> Times;

		float TimeOf(uint32_t frame) const {
			return frame + 1 >= Frames ? Clip.Duration : Step * static_cast<float>(frame);
		}

		void Measure(uint32_t frames, float step) {
			Frames = frames;
			Step = step;
			Channels.clear();
			for (const assets::AnimationChannel &source : Clip.Channels) {
				Channel channel;
				channel.Joint = source.Joint;
				std::array<float, 4> nearest;
				nearest.fill(1.0f);
				for (uint32_t frame = 0; frame < frames; frame++) {
					channel.Samples.push_back(assets::SampleChannel(source, TimeOf(frame)).Orthonormalize());
					const std::array<float, 7> numbers = NumbersOf(channel.Samples.back());
					for (size_t axis = 0; axis < 4; axis++)
						nearest[axis] = std::min(nearest[axis], std::abs(numbers[axis]));
				}
				const size_t best = static_cast<size_t>(std::ranges::max_element(nearest) - nearest.begin());
				channel.Left = nearest[best] >= 0.2f ? best : KEEPS_ALL;
				for (uint32_t frame = 0; frame < frames; frame++) {
					CFrame &sample = channel.Samples[frame];
					const bool flip =
						channel.Left < 4
							? NumbersOf(sample)[channel.Left] < 0.0f
							: frame > 0 &&
								  glm::dot(sample.Rotation(), channel.Samples[frame - 1].Rotation()) < 0.0f;
					if (flip) sample = CFrame(sample.Position, -sample.Rotation());
				}
				for (size_t axis = 0; axis < 7; axis++) {
					if (axis == channel.Left) continue;
					float low = std::numeric_limits<float>::max(), high = -low;
					for (const CFrame &sample : channel.Samples) {
						low = std::min(low, NumbersOf(sample)[axis]);
						high = std::max(high, NumbersOf(sample)[axis]);
					}
					channel.Low[axis] = low;
					channel.Span[axis] = high - low;
				}
				Channels.push_back(std::move(channel));
			}
			std::set<float> times;
			for (const assets::AnimationChannel &channel : Clip.Channels)
				for (const assets::AnimationKeyframe &key : channel.Keys)
					times.insert(key.Time);
			for (uint32_t frame = 0; frame < Frames; frame++) {
				times.insert(TimeOf(frame));
				if (frame + 1 < Frames) times.insert(0.5f * (TimeOf(frame) + TimeOf(frame + 1)));
			}
			Times.assign(times.begin(), times.end());
		}

		void Appraise() {
			std::vector<float> reach(Rig.size(), How.ShellDistance);
			for (size_t joint = Rig.size(); joint-- > 0;)
				if (Rig[joint].Parent != assets::MeshJoint::NO_PARENT)
					reach[Rig[joint].Parent] = std::max(
						reach[Rig[joint].Parent], reach[joint] + Rig[joint].Rest.Position.Magnitude()
					);
			for (Channel &channel : Channels)
				for (int bits = 0; bits <= MOST_BITS; bits++) {
					channel.TurnBits = channel.MoveBits = bits;
					for (uint32_t frame = 0; frame < Frames; frame++) {
						const std::array<float, 7> one = NumbersOf(channel.Samples[frame]),
												   other = NumbersOf(channel.Through(frame));
						float apart = 0.0f, across = 0.0f, square = 0.0f;
						for (size_t axis = 0; axis < 4; axis++) {
							apart += (one[axis] - other[axis]) * (one[axis] - other[axis]);
							across += (one[axis] + other[axis]) * (one[axis] + other[axis]);
						}
						for (size_t axis = 4; axis < 7; axis++)
							square += (other[axis] - one[axis]) * (other[axis] - one[axis]);
						channel.TurnPrice[static_cast<size_t>(bits)] = std::max(
							channel.TurnPrice[static_cast<size_t>(bits)],
							2.0f * reach[channel.Joint] * std::sqrt(std::min(apart, across))
						);
						channel.MovePrice[static_cast<size_t>(bits)] =
							std::max(channel.MovePrice[static_cast<size_t>(bits)], std::sqrt(square));
					}
				}
		}

		void Allot(float share) {
			const auto fewest = [share](const auto &prices) {
				int bits = 0;
				while (bits < MOST_BITS && prices[static_cast<size_t>(bits)] > share)
					bits++;
				return bits;
			};
			for (Channel &channel : Channels) {
				channel.TurnBits = fewest(channel.TurnPrice);
				channel.MoveBits = fewest(channel.MovePrice);
			}
		}

		CFrame Sample(const Channel &channel, float time) const {
			if (!(time > 0.0f)) return channel.Through(0);
			if (time >= Clip.Duration) return channel.Through(Frames - 1);
			const uint32_t before = std::min(static_cast<uint32_t>(time / Step), Frames - 2);
			const float from = TimeOf(before), to = TimeOf(before + 1);
			return channel.Through(before).Lerp(
				channel.Through(before + 1), std::clamp((time - from) / (to - from), 0.0f, 1.0f)
			);
		}

		float Worst() const {
			std::vector<CFrame> offsets(Rig.size()), source(Rig.size()), stored(Rig.size());
			float worst = 0.0f;
			for (const float time : Times) {
				assets::SampleOffsets(Clip, time, offsets);
				assets::PlaceJoints(Rig, offsets, source);
				std::ranges::fill(offsets, CFrame{});
				for (const Channel &channel : Channels)
					offsets[channel.Joint] = Sample(channel, time);
				assets::PlaceJoints(Rig, offsets, stored);
				const float shell = How.ShellDistance;
				for (size_t joint = 0; joint < Rig.size(); joint++)
					for (const Vector3 &point :
						 {Vector3{}, Vector3{shell, 0, 0}, Vector3{0, shell, 0}, Vector3{0, 0, shell}})
						worst = std::max(
							worst,
							(source[joint].PointToWorldSpace(point) - stored[joint].PointToWorldSpace(point))
								.Magnitude()
						);
			}
			return worst;
		}

		std::vector<std::byte> Bytes() const {
			core::ByteWriter writer;
			writer.WriteUInt32(assets::CompressedAnimation::MAGIC);
			writer.WriteUInt16(assets::CompressedAnimation::VERSION);
			writer.WriteFloat(Clip.Duration);
			writer.WriteUInt32(Frames);
			writer.WriteFloat(Step);
			writer.WriteUInt16(static_cast<uint16_t>(Channels.size()));
			for (const Channel &channel : Channels) {
				writer.WriteUInt16(channel.Joint);
				writer.WriteUInt8(static_cast<uint8_t>(channel.TurnBits));
				writer.WriteUInt8(static_cast<uint8_t>(channel.MoveBits));
				writer.WriteUInt8(
					channel.Left == KEEPS_ALL ? STORED_KEEPS_ALL : static_cast<uint8_t>(channel.Left)
				);
				for (size_t axis = 0; axis < 7; axis++)
					if (axis != channel.Left) {
						writer.WriteFloat(channel.Low[axis]);
						writer.WriteFloat(channel.Span[axis]);
					}
			}
			std::vector<uint8_t> packed;
			size_t cursor = 0;
			for (uint32_t frame = 0; frame < Frames; frame++)
				for (const Channel &channel : Channels)
					for (size_t axis = 0; axis < 7; axis++) {
						if (axis == channel.Left) continue;
						const uint32_t value = Quantise(
							NumbersOf(channel.Samples[frame])[axis],
							channel.Low[axis],
							channel.Span[axis],
							channel.BitsOf(axis)
						);
						for (int bit = 0; bit < channel.BitsOf(axis); bit++, cursor++) {
							if (cursor / 8 == packed.size()) packed.push_back(0);
							packed[cursor / 8] |= static_cast<uint8_t>(((value >> bit) & 1u) << (cursor % 8));
						}
					}
			writer.WriteUInt32(static_cast<uint32_t>(packed.size()));
			writer.WriteRaw(packed.data(), packed.size());
			// No markers and no curves.
			writer.WriteUInt32(0);
			writer.WriteUInt32(0);
			return writer.TakeBytes();
		}

		// Empty when no rate keeps the bound.
		std::vector<std::byte> Run() {
			constexpr float FASTEST = 240.0f;
			float closest = 1.0f;
			for (const assets::AnimationChannel &channel : Clip.Channels)
				for (size_t key = 1; key < channel.Keys.size(); key++)
					if (key + 1 < channel.Keys.size() || channel.Keys.size() == 2)
						closest = std::min(closest, channel.Keys[key].Time - channel.Keys[key - 1].Time);
			std::set<float> rates{FASTEST, std::min(1.0f / closest, FASTEST)};
			for (float rate = How.SampleRate; rate < FASTEST; rate *= 2.0f)
				rates.insert(rate);
			rates.erase(rates.begin(), rates.lower_bound(How.SampleRate));
			for (const float rate : rates) {
				const double frames = std::ceil(double(Clip.Duration) * rate - 1e-3) + 1.0;
				Measure(std::max(2u, static_cast<uint32_t>(frames)), std::min(1.0f / rate, Clip.Duration));
				if (Worst() > How.MaximumError) continue;
				Appraise();
				float low = 0.0f, high = How.MaximumError;
				for (int round = 0; round < 10; round++) {
					const float share = round == 0 ? high : 0.5f * (low + high);
					Allot(share);
					(Worst() <= How.MaximumError ? low : high) = share;
					if (low == high) break;
				}
				Allot(low);
				return Bytes();
			}
			return {};
		}
	};

	// One clip in its own world with every joint of the rig placed.
	struct SlowPlaced {
		struct Moment {
			CFrame Root;
			Vector3 Hips, Left, Right;
		};
		const std::vector<assets::MeshJoint> &Rig;
		const assets::AnimationData &Clip;
		bool Looped = false;

		Moment Inside(float time) const {
			std::vector<CFrame> offsets(Rig.size()), placed(Rig.size());
			assets::SampleOffsets(Clip, time, offsets);
			assets::PlaceJoints(Rig, offsets, placed);
			return {
				assets::PlanarFrame(placed[0]),
				placed[assets::JointNamed(Rig, "Hips")].Position,
				placed[assets::JointNamed(Rig, "LeftFoot")].Position,
				placed[assets::JointNamed(Rig, "RightFoot")].Position
			};
		}

		Moment At(float time) const {
			if (Looped) {
				const CFrame cycle = Inside(Clip.Duration).Root * Inside(0.0f).Root.Inverse();
				const float turns = std::floor(time / Clip.Duration);
				Moment moment = Inside(std::clamp(time - turns * Clip.Duration, 0.0f, Clip.Duration));
				CFrame carried;
				for (int turn = 0; turn < static_cast<int>(std::abs(turns)); turn++)
					carried = turns > 0.0f ? carried * cycle : carried * cycle.Inverse();
				return {
					carried * moment.Root,
					carried.PointToWorldSpace(moment.Hips),
					carried.PointToWorldSpace(moment.Left),
					carried.PointToWorldSpace(moment.Right)
				};
			}
			const float held = std::clamp(time, 0.0f, Clip.Duration);
			Moment moment = Inside(held);
			if (time == held) return moment;
			const float step = std::min(0.1f, Clip.Duration * 0.5f);
			const float inner = time < 0.0f ? held + step : held - step;
			const Vector3 drift =
				(moment.Root.Position - Inside(inner).Root.Position) * ((time - held) / (held - inner));
			moment.Root.Position = moment.Root.Position + drift;
			return {moment.Root, moment.Hips + drift, moment.Left + drift, moment.Right + drift};
		}
	};

	// A frame's trajectory, feet and speeds before they are divided by their spread.
	std::array<float, 27> SlowRow(const SlowPlaced &clip, const std::array<float, 3> &horizon, float time) {
		constexpr float STEP = 1.0f / 60.0f;
		std::array<float, 27> row{};
		const auto put = [&](size_t at, const Vector3 &value) {
			row[at] = value.X;
			row[at + 1] = value.Y;
			row[at + 2] = value.Z;
		};
		const SlowPlaced::Moment now = clip.At(time), before = clip.At(time - STEP),
								 after = clip.At(time + STEP);
		const CFrame inverse = now.Root.Inverse();
		for (size_t point = 0; point < 3; point++) {
			const CFrame later = inverse * clip.At(time + horizon[point]).Root;
			row[point * 2] = later.Position.X;
			row[point * 2 + 1] = later.Position.Z;
			row[6 + point * 2] = later.LookVector().X;
			row[6 + point * 2 + 1] = later.LookVector().Z;
		}
		put(12, inverse.PointToWorldSpace(now.Left));
		put(15, inverse.PointToWorldSpace(now.Right));
		const auto speed = [&](const Vector3 &from, const Vector3 &to) {
			return inverse.VectorToWorldSpace((to - from) * (0.5f / STEP));
		};
		put(18, speed(before.Left, after.Left));
		put(21, speed(before.Right, after.Right));
		put(24, speed(before.Hips, after.Hips));
		return row;
	}

	std::vector<std::byte> LibraryBytes(
		const std::vector<assets::MeshJoint> &rig, const std::vector<assets::LocomotionClip> &clips
	) {
		std::vector<assets::PoseDatabaseSource> sources;
		for (const assets::LocomotionClip &clip : clips)
			sources.push_back({clip.Name, &clip.Clip, clip.Looped});
		assets::PoseDatabase database;
		std::string error;
		const bool built = assets::BuildPoseDatabase(rig, sources, {}, database, error);
		INFO(error);
		REQUIRE(built);
		core::ByteWriter writer;
		REQUIRE(database.Write(writer));
		return writer.TakeBytes();
	}

	// Workers for as long as it lives, unless there were some.
	struct Workers {
		bool Started = parallel::Jobs::WorkerCount() == 0;
		Workers() {
			if (Started) parallel::Jobs::Start(4);
		}
		~Workers() {
			parallel::SetForceSerialCompute(false);
			if (Started) parallel::Jobs::Stop();
		}
	};
}

TEST_CASE("a clip compresses to the bytes the slow way gives", "[assets][animation]") {
	using namespace motion_bake_test;
	const std::vector<assets::MeshJoint> rig = assets::LocomotionRig();
	std::vector<assets::LocomotionClip> clips = assets::MakeLocomotionSet();
	size_t compared = 0;
	const auto same = [&](const std::string &name,
						  const std::vector<assets::MeshJoint> &joints,
						  const assets::AnimationData &clip,
						  const assets::CompressionSettings &settings) {
		CAPTURE(name, settings.MaximumError, settings.SampleRate);
		assets::CompressedAnimation packed;
		std::string error;
		const bool made = assets::CompressAnimation(joints, clip, settings, packed, error);
		SlowCompression slow{joints, clip, settings, 0, 0.0f, {}, {}};
		const std::vector<std::byte> expected = slow.Run();
		REQUIRE(made == !expected.empty());
		if (!made) return;
		core::ByteWriter writer;
		REQUIRE(packed.Write(writer));
		CHECK(std::ranges::equal(writer.Bytes(), expected));
		compared++;
	};
	for (const std::string_view name : {"Idle", "Walk", "RunSpinLeft", "PivotAbout"}) {
		const auto found = std::ranges::find(clips, name, &assets::LocomotionClip::Name);
		REQUIRE(found != clips.end());
		assets::AnimationData clip = found->Clip;
		clip.Curves.clear();
		clip.Markers.clear();
		assets::CompressionSettings settings;
		settings.MaximumError = 0.005f;
		same(found->Name, rig, clip, settings);
		// A bound no share of it meets at first, and a joint nothing drives.
		settings.MaximumError = 0.0006f;
		clip.Channels.erase(clip.Channels.begin() + 2);
		same(found->Name + " without a spine", rig, clip, settings);
	}
	// Keys of its own for each joint, two roots, and turns past half a circle.
	std::vector<assets::MeshJoint> loose(4);
	loose[1].Parent = 0;
	loose[1].Rest = CFrame(Vector3{0, 1, 0});
	loose[3].Parent = 2;
	loose[3].Rest = CFrame(Vector3{2, 0, 0});
	assets::AnimationData odd;
	odd.Duration = 1.37f;
	const auto turned = [](float angle, const Vector3 &at) {
		return CFrame(at, glm::angleAxis(angle, glm::normalize(glm::vec3(1, 2, 0.5f))));
	};
	odd.Channels = {
		{0, {{0.0f, {}}, {0.31f, turned(2.0f, {1, 0, 0})}, {1.37f, turned(4.5f, {0, 3, 0})}}},
		{1, {{0.0f, turned(1.0f, {})}}},
		{3, {{0.1f, turned(0.2f, {0, 0, 1})}, {0.9f, turned(3.0f, {0, 0, -1})}}},
	};
	REQUIRE(odd.IsValid());
	for (const float bound : {0.05f, 0.004f})
		same("odd", loose, odd, {bound, 0.5f, 30.0f});
	// Some bounds are past what any rate keeps, and both ways must say so.
	CHECK(compared >= 5);
}

TEST_CASE("a pose library holds the rows the slow way gives, on any number of lanes", "[assets][animation]") {
	using namespace motion_bake_test;
	const std::vector<assets::MeshJoint> rig = assets::LocomotionRig();
	std::vector<assets::LocomotionClip> clips = assets::MakeLocomotionSet();
	std::vector<assets::PoseDatabaseSource> sources;
	for (const assets::LocomotionClip &clip : clips)
		sources.push_back({clip.Name, &clip.Clip, clip.Looped});
	assets::PoseDatabase database;
	std::string error;
	REQUIRE(assets::BuildPoseDatabase(rig, sources, {}, database, error));

	std::vector<std::array<float, 27>> rows;
	for (const assets::LocomotionClip &clip : clips) {
		const SlowPlaced placed{rig, clip.Clip, clip.Looped};
		const uint32_t frames = database.Clips()[database.ClipNamed(clip.Name)].FrameCount;
		for (uint32_t frame = 0; frame < frames; frame++)
			rows.push_back(SlowRow(
				placed,
				database.Settings().Horizon,
				static_cast<float>(frame) / database.Settings().SampleRate
			));
	}
	REQUIRE(rows.size() == database.FrameCount());
	// The spread every group is divided by, as the library works it out.
	const assets::PoseDatabaseSettings how;
	struct Group {
		size_t First, Count;
		float Weight;
	};
	std::vector<Group> groups{
		{12, 6, how.FootPositionWeight}, {18, 6, how.FootVelocityWeight}, {24, 3, how.HipVelocityWeight}
	};
	for (size_t point = 0; point < 3; point++) {
		groups.push_back({point * 2, 2, how.TrajectoryPositionWeight});
		groups.push_back({6 + point * 2, 2, how.TrajectoryDirectionWeight});
	}
	size_t wrong = 0;
	for (const auto &[first, count, weight] : groups) {
		std::array<float, 27> centre{};
		double variance = 0.0;
		for (size_t at = first; at < first + count; at++) {
			double sum = 0.0, squares = 0.0;
			for (const auto &row : rows)
				sum += row[at];
			const double mean = sum / static_cast<double>(rows.size());
			for (const auto &row : rows)
				squares += (row[at] - mean) * (row[at] - mean);
			variance += squares / static_cast<double>(rows.size());
			centre[at] = static_cast<float>(mean);
		}
		const float scale = static_cast<float>(weight / std::sqrt(variance / static_cast<double>(count)));
		for (uint32_t frame = 0; frame < rows.size(); frame++)
			for (size_t at = first; at < first + count; at++)
				if (database.FrameRow(frame)[at] != (rows[frame][at] - centre[at]) * scale) wrong++;
	}
	CHECK(wrong == 0);

	const Workers workers;
	parallel::SetForceSerialCompute(true);
	const std::vector<std::byte> alone = LibraryBytes(rig, assets::MakeLocomotionSet());
	parallel::SetForceSerialCompute(false);
	for (int again = 0; again < 3; again++)
		CHECK(LibraryBytes(rig, assets::MakeLocomotionSet()) == alone);
}

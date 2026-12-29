#include <engine/assets/AnimationPose.hpp>
#include <engine/assets/PoseDatabase.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace engine::assets {
	namespace {
		constexpr size_t LANES = 8;
		constexpr uint32_t SMALL = 16;
		constexpr uint32_t LARGE = 64;
		constexpr float MAXIMUM_WEIGHT = 100.0f;
		// What a clip that ends must still have left to be worth choosing.
		constexpr float TAIL = 0.2f;

		using Row = PoseDatabase::Row;

		// Row layout, and the runs that share one spread.
		constexpr size_t AHEAD = 0, FACING = 6, FEET = 12, FOOT_SPEED = 18, HIP_SPEED = 24, CONTACT = 27,
						 ENDING = 29;

		// The sum of eight running totals, always in this order: a search and its
		// bound must add the same way for the bound to hold after rounding.
		float Total(const std::array<float, LANES> &lanes) {
			return ((lanes[0] + lanes[1]) + (lanes[2] + lanes[3])) +
				   ((lanes[4] + lanes[5]) + (lanes[6] + lanes[7]));
		}

		float DistanceOf(const Row &query, const Row &row) {
			std::array<float, LANES> lanes{};
			for (size_t block = 0; block < PoseDatabase::WIDTH; block += LANES)
				for (size_t lane = 0; lane < LANES; lane++) {
					const float away = std::abs(query[block + lane] - row[block + lane]);
					lanes[lane] += away * away;
				}
			return Total(lanes);
		}

		// How far a query is outside a box, which no row in it can be nearer than.
		float BoundOf(const Row &query, const Row &low, const Row &high) {
			std::array<float, LANES> lanes{};
			for (size_t block = 0; block < PoseDatabase::WIDTH; block += LANES)
				for (size_t lane = 0; lane < LANES; lane++) {
					const float value = query[block + lane];
					const float away =
						std::max(std::max(low[block + lane] - value, value - high[block + lane]), 0.0f);
					lanes[lane] += away * away;
				}
			return Total(lanes);
		}

		bool Weight(float value) {
			return std::isfinite(value) && value >= 0.0f && value <= MAXIMUM_WEIGHT;
		}

		bool Named(std::string_view name) {
			return !name.empty() && name.size() <= Animation::MAXIMUM_NAME_BYTES;
		}

		bool Usable(const PoseDatabaseSettings &settings) {
			const auto &ahead = settings.Horizon;
			return std::isfinite(settings.SampleRate) && settings.SampleRate >= 1.0f &&
				   settings.SampleRate <= 240.0f && ahead[0] > 0.0f && ahead[1] > ahead[0] &&
				   ahead[2] > ahead[1] && ahead[2] <= 10.0f && Named(settings.LeftFoot) &&
				   Named(settings.RightFoot) && Named(settings.Hips) && Named(settings.LeftContact) &&
				   Named(settings.RightContact) && Weight(settings.TrajectoryPositionWeight) &&
				   Weight(settings.TrajectoryDirectionWeight) && Weight(settings.FootPositionWeight) &&
				   Weight(settings.FootVelocityWeight) && Weight(settings.HipVelocityWeight) &&
				   Weight(settings.ContactWeight) && Weight(settings.EndingWeight);
		}

		// Rows a clip makes. A loop's last sample is its first, so it is not kept
		// twice, and one shorter than a sample makes none: stepping a second ahead
		// of it would go round it without end.
		double FramesOf(float duration, float rate, bool looped) {
			const double samples = std::floor(static_cast<double>(duration) * rate + 1e-3);
			return looped ? samples : samples + 1.0;
		}

		// The joints one row reads.
		struct Watched {
			uint16_t Hips = 0, Left = 0, Right = 0;
		};

		// One clip placed in its own world, past either end too: a loop travels on
		// by its own cycle, and a clip that ends coasts the way it was going.
		class PlacedClip {
		  public:
			struct Moment {
				core::CFrame Root;
				core::Vector3 Hips, Left, Right;
			};

			PlacedClip(
				std::span<const MeshJoint> rig, const PoseDatabaseSource &source, const Watched &watched
			)
				: Rig(rig), Clip(*source.Clip), Looped(source.Looped), Watch(watched), Placed(rig.size()) {
				std::vector<uint8_t> needed(rig.size(), 0);
				needed[0] = 1;
				for (const uint16_t end : {watched.Hips, watched.Left, watched.Right})
					for (uint16_t joint = end; joint != MeshJoint::NO_PARENT; joint = rig[joint].Parent)
						needed[joint] = 1;
				for (uint16_t joint = 0; joint < rig.size(); joint++)
					if (needed[joint] != 0) Chain.push_back({joint, ChannelOf(Clip, joint)});
				const core::CFrame first = Inside(0.0f, true).Root;
				Cycle = Inside(Clip.Duration, true).Root * first.Inverse();
			}

			// The root and the three watched joints.
			Moment At(float time) {
				return Reach(time, false);
			}

			// The root alone, which is all a point ahead asks for.
			core::CFrame RootAt(float time) {
				return Reach(time, true).Root;
			}

		  private:
			// One joint a row reads through, and what drives it.
			struct Link {
				uint16_t Joint = 0;
				const AnimationChannel *Channel = nullptr;
			};

			Moment Reach(float time, bool rootOnly) {
				if (Looped) {
					const float turns = std::floor(time / Clip.Duration);
					Moment moment =
						Inside(std::clamp(time - turns * Clip.Duration, 0.0f, Clip.Duration), rootOnly);
					core::CFrame carried;
					for (int turn = 0; turn < static_cast<int>(std::abs(turns)); turn++)
						carried = turns > 0.0f ? carried * Cycle : carried * Cycle.Inverse();
					moment.Root = carried * moment.Root;
					if (rootOnly) return moment;
					moment.Hips = carried.PointToWorldSpace(moment.Hips);
					moment.Left = carried.PointToWorldSpace(moment.Left);
					moment.Right = carried.PointToWorldSpace(moment.Right);
					return moment;
				}
				const float held = std::clamp(time, 0.0f, Clip.Duration);
				Moment moment = Inside(held, rootOnly);
				if (time == held) return moment;
				// The last tenth of a second says which way it was going.
				const float step = std::min(0.1f, Clip.Duration * 0.5f);
				const float inner = time < 0.0f ? held + step : held - step;
				const Moment before = Inside(inner, rootOnly);
				const core::Vector3 drift =
					(moment.Root.Position - before.Root.Position) * ((time - held) / (held - inner));
				moment.Root.Position = moment.Root.Position + drift;
				moment.Hips = moment.Hips + drift;
				moment.Left = moment.Left + drift;
				moment.Right = moment.Right + drift;
				return moment;
			}

			// Places the joints a row reads through and no others, parents first.
			Moment Inside(float time, bool rootOnly) {
				for (const Link &link : Chain) {
					const MeshJoint &joint = Rig[link.Joint];
					const core::CFrame local =
						joint.Rest *
						(link.Channel == nullptr ? core::CFrame{} : SampleChannel(*link.Channel, time));
					Placed[link.Joint] =
						joint.Parent == MeshJoint::NO_PARENT ? local : Placed[joint.Parent] * local;
					// The first link is the root.
					if (rootOnly) return {PlanarFrame(Placed[0]), {}, {}, {}};
				}
				return {
					PlanarFrame(Placed[0]),
					Placed[Watch.Hips].Position,
					Placed[Watch.Left].Position,
					Placed[Watch.Right].Position
				};
			}

			std::span<const MeshJoint> Rig;
			const AnimationData &Clip;
			bool Looped;
			Watched Watch;
			core::CFrame Cycle;
			std::vector<Link> Chain;
			std::vector<core::CFrame> Placed;
		};

		void Put(Row &row, size_t at, const core::Vector3 &value) {
			row[at] = value.X;
			row[at + 1] = value.Y;
			row[at + 2] = value.Z;
		}

		// Reads one frame's raw values.
		Row Measure(
			PlacedClip &clip, const PoseDatabaseSource &source, const PoseDatabaseSettings &how, float time
		) {
			Row row{};
			const PlacedClip::Moment now = clip.At(time);
			const core::CFrame inverse = now.Root.Inverse();
			for (size_t point = 0; point < how.Horizon.size(); point++) {
				const core::CFrame later = inverse * clip.RootAt(time + how.Horizon[point]);
				const core::Vector3 facing = later.LookVector();
				row[AHEAD + point * 2] = later.Position.X;
				row[AHEAD + point * 2 + 1] = later.Position.Z;
				row[FACING + point * 2] = facing.X;
				row[FACING + point * 2 + 1] = facing.Z;
			}
			Put(row, FEET, inverse.PointToWorldSpace(now.Left));
			Put(row, FEET + 3, inverse.PointToWorldSpace(now.Right));
			constexpr float STEP = 1.0f / 60.0f;
			const PlacedClip::Moment before = clip.At(time - STEP), after = clip.At(time + STEP);
			const auto speed = [&](const core::Vector3 &from, const core::Vector3 &to) {
				return inverse.VectorToWorldSpace((to - from) * (0.5f / STEP));
			};
			Put(row, FOOT_SPEED, speed(before.Left, after.Left));
			Put(row, FOOT_SPEED + 3, speed(before.Right, after.Right));
			Put(row, HIP_SPEED, speed(before.Hips, after.Hips));
			const AnimationCurve *left = CurveOf(*source.Clip, how.LeftContact);
			const AnimationCurve *right = CurveOf(*source.Clip, how.RightContact);
			row[CONTACT] = left == nullptr ? 0.0f : SampleCurve(*left, time);
			row[CONTACT + 1] = right == nullptr ? 0.0f : SampleCurve(*right, time);
			row[ENDING] = source.Looped ? 0.0f : 1.0f;
			return row;
		}
	}

	bool BuildPoseDatabase(
		std::span<const MeshJoint> rig,
		std::span<const PoseDatabaseSource> clips,
		const PoseDatabaseSettings &settings,
		PoseDatabase &out,
		std::string &error
	) {
		const auto refuse = [&](std::string why) {
			error = std::move(why);
			return false;
		};
		if (!Usable(settings)) return refuse("the pose database settings are out of range");
		if (!ValidRig(rig)) return refuse("the rig has no joints, too many, or a joint before its parent");
		if (clips.empty() || clips.size() > PoseDatabase::MAXIMUM_CLIPS)
			return refuse("a pose database holds 1 to 4096 clips");
		const Watched watched{
			JointNamed(rig, settings.Hips),
			JointNamed(rig, settings.LeftFoot),
			JointNamed(rig, settings.RightFoot)
		};
		for (const auto &[joint, name] :
			 {std::pair{watched.Hips, &settings.Hips},
			  std::pair{watched.Left, &settings.LeftFoot},
			  std::pair{watched.Right, &settings.RightFoot}})
			if (joint == MeshJoint::NO_PARENT) return refuse("the rig has no joint named " + *name);

		PoseDatabase built;
		built.How = settings;
		std::unordered_set<std::string_view> names;
		uint64_t frames = 0;
		for (const PoseDatabaseSource &source : clips) {
			if (!Named(source.Name) || !names.insert(source.Name).second)
				return refuse(
					"clip names must be distinct, filled in and at most 64 bytes: '" + source.Name + "'"
				);
			if (source.Clip == nullptr || !source.Clip->IsValid())
				return refuse("clip " + source.Name + " is not a valid clip");
			if (source.Clip->Channels.back().Joint >= rig.size())
				return refuse("clip " + source.Name + " drives a joint the rig does not have");
			const double count = FramesOf(source.Clip->Duration, settings.SampleRate, source.Looped);
			if (count < 1.0) return refuse("clip " + source.Name + " loops in less than one sample");
			if (count + static_cast<double>(frames) > PoseDatabase::MAXIMUM_FRAMES)
				return refuse("the clips make more than 1048576 frames");
			built.Library.push_back(
				{source.Name,
				 static_cast<uint32_t>(frames),
				 static_cast<uint32_t>(count),
				 source.Clip->Duration,
				 source.Looped}
			);
			frames += static_cast<uint64_t>(count);
		}

		built.Rows.resize(frames);
		built.Offered.resize(frames);
		{
			ENGINE_PROFILE_CAT("measure pose rows", core::ProfileCategory::Animation);
			// Every row has its place before any is read, so the order the clips
			// finish in changes nothing.
			parallel::Jobs::For(
				clips.size(),
				1,
				[&](size_t begin, size_t end) {
					for (size_t index = begin; index < end; index++) {
						PlacedClip placed(rig, clips[index], watched);
						const PoseDatabaseClip &clip = built.Library[index];
						for (uint32_t frame = 0; frame < clip.FrameCount; frame++) {
							const float time = static_cast<float>(frame) / settings.SampleRate;
							built.Rows[clip.FirstFrame + frame] =
								Measure(placed, clips[index], settings, time);
							// A clip too short to have anything but a tail still offers its start.
							built.Offered[clip.FirstFrame + frame] =
								clip.Looped || frame == 0 || time + TAIL <= clip.Duration ? 1 : 0;
						}
					}
				},
				2
			);
		}

		// One spread for each group, so its axes keep their proportions.
		const auto group = [&](size_t first, size_t count, float weight) {
			double variance = 0.0;
			for (size_t at = first; at < first + count; at++) {
				double sum = 0.0, squares = 0.0;
				for (const Row &row : built.Rows)
					sum += row[at];
				const double mean = sum / static_cast<double>(built.Rows.size());
				for (const Row &row : built.Rows)
					squares += (row[at] - mean) * (row[at] - mean);
				variance += squares / static_cast<double>(built.Rows.size());
				built.Centre[at] = static_cast<float>(mean);
			}
			const double spread = std::sqrt(variance / static_cast<double>(count));
			// A group that never changes says nothing about which frame is better.
			const float scale = spread > 1e-5 ? static_cast<float>(weight / spread) : 0.0f;
			for (size_t at = first; at < first + count; at++)
				built.Scale[at] = scale;
		};
		for (size_t point = 0; point < settings.Horizon.size(); point++) {
			group(AHEAD + point * 2, 2, settings.TrajectoryPositionWeight);
			group(FACING + point * 2, 2, settings.TrajectoryDirectionWeight);
		}
		group(FEET, 6, settings.FootPositionWeight);
		group(FOOT_SPEED, 6, settings.FootVelocityWeight);
		group(HIP_SPEED, 3, settings.HipVelocityWeight);
		group(CONTACT, 2, settings.ContactWeight);
		// A yes or no, not a measurement: no spread to divide by.
		built.Scale[ENDING] = settings.EndingWeight;
		for (Row &row : built.Rows)
			for (size_t at = 0; at < PoseDatabase::FEATURES; at++) {
				row[at] = (row[at] - built.Centre[at]) * built.Scale[at];
				if (!std::isfinite(row[at])) return refuse("the clips move too far or too fast to measure");
			}
		built.Enclose();
		out = std::move(built);
		return true;
	}

	void PoseDatabase::Enclose() {
		const auto build = [&](std::vector<Box> &boxes, uint32_t run) {
			boxes.assign((Rows.size() + run - 1) / run, Box{});
			for (Box &box : boxes) {
				box.Low.fill(std::numeric_limits<float>::max());
				box.High.fill(std::numeric_limits<float>::lowest());
			}
			for (size_t frame = 0; frame < Rows.size(); frame++) {
				if (Offered[frame] == 0) continue;
				Box &box = boxes[frame / run];
				box.Empty = false;
				for (size_t at = 0; at < WIDTH; at++) {
					box.Low[at] = std::min(box.Low[at], Rows[frame][at]);
					box.High[at] = std::max(box.High[at], Rows[frame][at]);
				}
			}
		};
		build(Small, SMALL);
		build(Large, LARGE);
	}

	uint32_t PoseDatabase::ClipOf(uint32_t frame) const {
		const auto after = std::ranges::upper_bound(Library, frame, {}, &PoseDatabaseClip::FirstFrame);
		return static_cast<uint32_t>(after - Library.begin()) - 1;
	}

	float PoseDatabase::TimeOf(uint32_t frame) const {
		return static_cast<float>(frame - Library[ClipOf(frame)].FirstFrame) / How.SampleRate;
	}

	uint32_t PoseDatabase::FrameAt(uint32_t clip, float time) const {
		const PoseDatabaseClip &run = Library[clip];
		if (!std::isfinite(time)) return run.FirstFrame;
		const float at = std::floor(std::clamp(time, 0.0f, run.Duration) * How.SampleRate + 0.5f);
		const uint32_t offset = static_cast<uint32_t>(at);
		// Past a loop's last kept frame is its first.
		if (offset >= run.FrameCount) return run.FirstFrame + (run.Looped ? 0 : run.FrameCount - 1);
		return run.FirstFrame + offset;
	}

	uint32_t PoseDatabase::ClipNamed(std::string_view name) const {
		const auto found = std::ranges::find(Library, name, &PoseDatabaseClip::Name);
		return found == Library.end() ? PoseMatch::NONE : static_cast<uint32_t>(found - Library.begin());
	}

	PoseDatabase::Row PoseDatabase::Query(uint32_t frame, const PoseTrajectory &trajectory) const {
		Row query = Rows[frame];
		const auto set = [&](size_t at, float value) { query[at] = (value - Centre[at]) * Scale[at]; };
		for (size_t point = 0; point < trajectory.Position.size(); point++) {
			set(AHEAD + point * 2, trajectory.Position[point].X);
			set(AHEAD + point * 2 + 1, trajectory.Position[point].Z);
			set(FACING + point * 2, trajectory.Facing[point].X);
			set(FACING + point * 2 + 1, trajectory.Facing[point].Z);
		}
		set(ENDING, 0.0f);
		return query;
	}

	float PoseDatabase::CostOf(const Row &query, uint32_t frame) const {
		return DistanceOf(query, Rows[frame]);
	}

	PoseMatch
	PoseDatabase::Search(const Row &query, PoseMatch best, uint32_t skipFirst, uint32_t skipLast) const {
		const uint32_t frames = FrameCount();
		best.Compared = 0;
		for (uint32_t large = 0; large < Large.size(); large++) {
			// A box no nearer than the best cannot hold a better row, and an equal
			// one would come later than it.
			const Box &outer = Large[large];
			if (outer.Empty || BoundOf(query, outer.Low, outer.High) >= best.Cost) continue;
			const uint32_t end = std::min(frames, (large + 1) * LARGE);
			for (uint32_t start = large * LARGE; start < end; start += SMALL) {
				const Box &inner = Small[start / SMALL];
				if (inner.Empty || BoundOf(query, inner.Low, inner.High) >= best.Cost) continue;
				for (uint32_t frame = start; frame < std::min(end, start + SMALL); frame++) {
					if (Offered[frame] == 0 || (frame >= skipFirst && frame < skipLast)) continue;
					best.Compared++;
					const float cost = DistanceOf(query, Rows[frame]);
					if (cost < best.Cost) {
						best.Cost = cost;
						best.Frame = frame;
					}
				}
			}
		}
		return best;
	}

	PoseMatch PoseDatabase::SearchEveryRow(
		const Row &query, PoseMatch best, uint32_t skipFirst, uint32_t skipLast
	) const {
		best.Compared = 0;
		for (uint32_t frame = 0; frame < FrameCount(); frame++) {
			if (Offered[frame] == 0 || (frame >= skipFirst && frame < skipLast)) continue;
			best.Compared++;
			const float cost = DistanceOf(query, Rows[frame]);
			if (cost < best.Cost) {
				best.Cost = cost;
				best.Frame = frame;
			}
		}
		return best;
	}

	bool PoseDatabase::Write(core::ByteWriter &writer) const {
		if (Rows.empty()) return false;
		writer.WriteUInt32(MAGIC);
		writer.WriteUInt16(VERSION);
		writer.WriteFloat(How.SampleRate);
		for (const float ahead : How.Horizon)
			writer.WriteFloat(ahead);
		for (const std::string *name :
			 {&How.LeftFoot, &How.RightFoot, &How.Hips, &How.LeftContact, &How.RightContact})
			writer.WriteString(*name);
		for (const float weight :
			 {How.TrajectoryPositionWeight,
			  How.TrajectoryDirectionWeight,
			  How.FootPositionWeight,
			  How.FootVelocityWeight,
			  How.HipVelocityWeight,
			  How.ContactWeight,
			  How.EndingWeight})
			writer.WriteFloat(weight);
		for (size_t at = 0; at < FEATURES; at++) {
			writer.WriteFloat(Centre[at]);
			writer.WriteFloat(Scale[at]);
		}
		writer.WriteUInt32(static_cast<uint32_t>(Library.size()));
		for (const PoseDatabaseClip &clip : Library) {
			writer.WriteString(clip.Name);
			writer.WriteUInt32(clip.FrameCount);
			writer.WriteFloat(clip.Duration);
			writer.WriteBool(clip.Looped);
		}
		for (size_t frame = 0; frame < Rows.size(); frame++) {
			writer.WriteUInt8(Offered[frame]);
			for (size_t at = 0; at < FEATURES; at++)
				writer.WriteFloat(Rows[frame][at]);
		}
		return true;
	}

	bool PoseDatabase::Read(core::ByteReader &reader, PoseDatabase &out) {
		if (reader.ReadUInt32() != MAGIC || reader.ReadUInt16() != VERSION) return false;
		PoseDatabase read;
		read.How.SampleRate = reader.ReadFloat();
		for (float &ahead : read.How.Horizon)
			ahead = reader.ReadFloat();
		for (std::string *name :
			 {&read.How.LeftFoot,
			  &read.How.RightFoot,
			  &read.How.Hips,
			  &read.How.LeftContact,
			  &read.How.RightContact}) {
			const std::string_view text = reader.ReadString();
			if (!Named(text)) return false;
			name->assign(text);
		}
		for (float *weight :
			 {&read.How.TrajectoryPositionWeight,
			  &read.How.TrajectoryDirectionWeight,
			  &read.How.FootPositionWeight,
			  &read.How.FootVelocityWeight,
			  &read.How.HipVelocityWeight,
			  &read.How.ContactWeight,
			  &read.How.EndingWeight})
			*weight = reader.ReadFloat();
		for (size_t at = 0; at < FEATURES; at++) {
			read.Centre[at] = reader.ReadFloat();
			read.Scale[at] = reader.ReadFloat();
			if (!std::isfinite(read.Centre[at]) || !std::isfinite(read.Scale[at]) || read.Scale[at] < 0.0f)
				return false;
		}
		const uint32_t clips = reader.ReadUInt32();
		if (reader.Failed() || !Usable(read.How) || clips == 0 || clips > MAXIMUM_CLIPS) return false;
		uint64_t frames = 0;
		std::unordered_set<std::string> names;
		for (uint32_t index = 0; index < clips; index++) {
			PoseDatabaseClip clip;
			const std::string_view name = reader.ReadString();
			clip.FirstFrame = static_cast<uint32_t>(frames);
			clip.FrameCount = reader.ReadUInt32();
			clip.Duration = reader.ReadFloat();
			clip.Looped = reader.ReadBool();
			if (reader.Failed() || !Named(name) || clip.FrameCount == 0 || !std::isfinite(clip.Duration) ||
				clip.Duration <= 0.0f ||
				FramesOf(clip.Duration, read.How.SampleRate, clip.Looped) != clip.FrameCount)
				return false;
			clip.Name.assign(name);
			frames += clip.FrameCount;
			if (frames > MAXIMUM_FRAMES || !names.insert(clip.Name).second) return false;
			read.Library.push_back(std::move(clip));
		}
		if (frames * (1 + FEATURES * sizeof(float)) > reader.Remaining()) return false;
		read.Rows.assign(frames, Row{});
		read.Offered.assign(frames, 0);
		for (size_t frame = 0; frame < frames; frame++) {
			read.Offered[frame] = reader.ReadBool() ? 1 : 0;
			for (size_t at = 0; at < FEATURES; at++) {
				read.Rows[frame][at] = reader.ReadFloat();
				if (!std::isfinite(read.Rows[frame][at])) return false;
			}
		}
		if (reader.Failed()) return false;
		read.Enclose();
		out = std::move(read);
		return true;
	}
}

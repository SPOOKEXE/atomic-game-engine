#include "AnimationTimeline.hpp"

#include <engine/assets/AnimationPose.hpp>
#include <engine/assets/CompressedAnimation.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>

namespace engine::assets {
	namespace {
		using core::CFrame;
		using core::Vector3;

		constexpr float FASTEST = 240.0f;
		// The largest number of a unit turn, with the rounding of a stored range.
		constexpr float LARGEST_TURN = 1.01f;

		std::array<float, 4> TurnOf(const CFrame &frame) {
			return {frame.QuaternionX, frame.QuaternionY, frame.QuaternionZ, frame.QuaternionW};
		}

		uint32_t Quantise(float value, float low, float span, uint8_t bits) {
			if (span <= 0.0f || bits == 0) return 0;
			const float most = static_cast<float>((1u << bits) - 1u);
			return static_cast<uint32_t>(std::clamp((value - low) / span, 0.0f, 1.0f) * most + 0.5f);
		}

		float Restore(uint32_t stored, float low, float span, uint8_t bits) {
			if (bits == 0) return low + span * 0.5f;
			return low + span * (static_cast<float>(stored) / static_cast<float>((1u << bits) - 1u));
		}

		// Puts the left-out number back and makes the turn a unit one.
		CFrame Assemble(std::array<float, 4> turn, uint8_t left, const Vector3 &move) {
			if (left < 4) {
				float square = 0.0f;
				for (size_t axis = 0; axis < 4; axis++)
					if (axis != left) square += turn[axis] * turn[axis];
				turn[left] = std::sqrt(std::max(0.0f, 1.0f - square));
			}
			const float length =
				std::sqrt(turn[0] * turn[0] + turn[1] * turn[1] + turn[2] * turn[2] + turn[3] * turn[3]);
			CFrame frame(move);
			if (!(length > 1e-6f)) return frame;
			frame.QuaternionX = turn[0] / length;
			frame.QuaternionY = turn[1] / length;
			frame.QuaternionZ = turn[2] / length;
			frame.QuaternionW = turn[3] / length;
			return frame;
		}

		// The farthest a joint and the three points held off it land apart.
		float Apart(const CFrame &one, const CFrame &other, float shell) {
			float worst = (one.Position - other.Position).Magnitude();
			for (const Vector3 &axis : {Vector3{shell, 0, 0}, Vector3{0, shell, 0}, Vector3{0, 0, shell}})
				worst = std::max(
					worst, (one.PointToWorldSpace(axis) - other.PointToWorldSpace(axis)).Magnitude()
				);
			return worst;
		}

		// Keys a second at the source's closest spacing.
		float KeyRateOf(const AnimationData &clip) {
			float closest = 1.0f;
			for (const AnimationChannel &channel : clip.Channels)
				for (size_t key = 1; key < channel.Keys.size(); key++)
					// The last key may be cut short by the clip's end.
					if (key + 1 < channel.Keys.size() || channel.Keys.size() == 2)
						closest = std::min(closest, channel.Keys[key].Time - channel.Keys[key - 1].Time);
			return std::min(1.0f / closest, FASTEST);
		}

		// Drops keys that sit on the line through their neighbours, to within a
		// thousandth of what the curve covers.
		AnimationCurve Straightened(const AnimationCurve &curve) {
			float low = curve.Keys.front().Value, high = low;
			for (const AnimationCurveKey &key : curve.Keys) {
				low = std::min(low, key.Value);
				high = std::max(high, key.Value);
			}
			const float slack = (high - low) * 0.001f;
			AnimationCurve kept{curve.Name, {curve.Keys.front()}};
			for (size_t from = 0; from + 1 < curve.Keys.size();) {
				size_t to = from + 1;
				// As far as one line still passes every key it would replace.
				while (to + 1 < curve.Keys.size()) {
					const AnimationCurveKey &start = curve.Keys[from], &end = curve.Keys[to + 1];
					bool straight = true;
					for (size_t key = from + 1; key <= to && straight; key++) {
						const float at = (curve.Keys[key].Time - start.Time) / (end.Time - start.Time);
						const float line = start.Value + (end.Value - start.Value) * at;
						straight = std::abs(line - curve.Keys[key].Value) <= slack;
					}
					if (!straight || to - from >= 512) break;
					to++;
				}
				kept.Keys.push_back(curve.Keys[to]);
				from = to;
			}
			return kept;
		}
	}

	// Reaches the private layout while a clip is being built.
	struct CompressionPass {
		using Channel = CompressedAnimation::Channel;

		// What each bit count costs a channel, on its own.
		struct Price {
			std::array<float, CompressedAnimation::MAXIMUM_BITS + 1> Turn, Move;
			// The farthest point the channel carries.
			float Reach = 0.0f;
		};

		std::span<const MeshJoint> Rig;
		const AnimationData &Clip;
		const CompressionSettings &How;
		CompressedAnimation Packed;
		// Every channel's source samples, frame by frame.
		std::vector<std::vector<CFrame>> Samples;
		std::vector<Price> Prices;

		// Samples at one rate and works out every channel's range.
		void Measure(uint32_t frames, float step) {
			Packed = {};
			Packed.Length = Clip.Duration;
			Packed.Frames = frames;
			Packed.Step = step;
			Packed.Markers = Clip.Markers;
			for (const AnimationCurve &curve : Clip.Curves)
				Packed.Curves.push_back(Straightened(curve));
			Samples.clear();
			Price endless;
			endless.Turn.fill(std::numeric_limits<float>::max());
			endless.Move.fill(std::numeric_limits<float>::max());
			Prices.assign(Clip.Channels.size(), endless);
			for (const AnimationChannel &source : Clip.Channels) {
				Channel channel;
				channel.Joint = source.Joint;
				std::vector<CFrame> &samples = Samples.emplace_back();
				std::array<float, 4> nearest;
				nearest.fill(1.0f);
				for (uint32_t frame = 0; frame < frames; frame++) {
					samples.push_back(SampleChannel(source, Packed.TimeOf(frame)).Orthonormalize());
					const std::array<float, 4> turn = TurnOf(samples.back());
					for (size_t axis = 0; axis < 4; axis++)
						nearest[axis] = std::min(nearest[axis], std::abs(turn[axis]));
				}
				const size_t best = static_cast<size_t>(std::ranges::max_element(nearest) - nearest.begin());
				// Near zero, a small error in the rest is a large one in the number
				// worked out from them.
				channel.Left =
					nearest[best] >= 0.2f ? static_cast<uint8_t>(best) : CompressedAnimation::KEEPS_ALL;
				std::array<float, 4> high;
				std::array<float, 3> far;
				channel.TurnLow.fill(std::numeric_limits<float>::max());
				channel.MoveLow.fill(std::numeric_limits<float>::max());
				high.fill(std::numeric_limits<float>::lowest());
				far.fill(std::numeric_limits<float>::lowest());
				for (uint32_t frame = 0; frame < frames; frame++) {
					CFrame &sample = samples[frame];
					const bool flip =
						channel.Left < 4
							? TurnOf(sample)[channel.Left] < 0.0f
							: frame > 0 && glm::dot(sample.Rotation(), samples[frame - 1].Rotation()) < 0.0f;
					if (flip) sample = CFrame(sample.Position, -sample.Rotation());
					const std::array<float, 4> turn = TurnOf(sample);
					const std::array<float, 3> move{sample.Position.X, sample.Position.Y, sample.Position.Z};
					for (size_t axis = 0; axis < 4; axis++) {
						channel.TurnLow[axis] = std::min(channel.TurnLow[axis], turn[axis]);
						high[axis] = std::max(high[axis], turn[axis]);
					}
					for (size_t axis = 0; axis < 3; axis++) {
						channel.MoveLow[axis] = std::min(channel.MoveLow[axis], move[axis]);
						far[axis] = std::max(far[axis], move[axis]);
					}
				}
				for (size_t axis = 0; axis < 4; axis++)
					channel.TurnSpan[axis] = high[axis] - channel.TurnLow[axis];
				for (size_t axis = 0; axis < 3; axis++)
					channel.MoveSpan[axis] = far[axis] - channel.MoveLow[axis];
				if (channel.Left < 4) channel.TurnLow[channel.Left] = channel.TurnSpan[channel.Left] = 0.0f;
				Packed.Channels.push_back(channel);
			}
		}

		// Tries every bit count on every channel alone.
		void Appraise() {
			std::vector<float> reach(Rig.size(), How.ShellDistance);
			for (size_t joint = Rig.size(); joint-- > 0;)
				if (Rig[joint].Parent != MeshJoint::NO_PARENT)
					reach[Rig[joint].Parent] = std::max(
						reach[Rig[joint].Parent], reach[joint] + Rig[joint].Rest.Position.Magnitude()
					);
			for (size_t index = 0; index < Packed.Channels.size(); index++) {
				const Channel &channel = Packed.Channels[index];
				Price &price = Prices[index];
				price.Turn.fill(0.0f);
				price.Move.fill(0.0f);
				price.Reach = reach[channel.Joint];
				for (uint8_t bits = 0; bits <= CompressedAnimation::MAXIMUM_BITS; bits++)
					for (const CFrame &sample : Samples[index]) {
						std::array<float, 4> turn = TurnOf(sample);
						for (size_t axis = 0; axis < 4; axis++)
							turn[axis] = Restore(
								Quantise(turn[axis], channel.TurnLow[axis], channel.TurnSpan[axis], bits),
								channel.TurnLow[axis],
								channel.TurnSpan[axis],
								bits
							);
						const CFrame turned = Assemble(turn, channel.Left, {});
						// How far the farthest carried point moves, from the difference
						// of the two quaternions: a dot product rounds small turns away.
						const std::array<float, 4> one = TurnOf(sample), other = TurnOf(turned);
						float apart = 0.0f, across = 0.0f;
						for (size_t axis = 0; axis < 4; axis++) {
							apart += (one[axis] - other[axis]) * (one[axis] - other[axis]);
							across += (one[axis] + other[axis]) * (one[axis] + other[axis]);
						}
						price.Turn[bits] = std::max(
							price.Turn[bits], 2.0f * price.Reach * std::sqrt(std::min(apart, across))
						);
						const std::array<float, 3> move{
							sample.Position.X, sample.Position.Y, sample.Position.Z
						};
						float square = 0.0f;
						for (size_t axis = 0; axis < 3; axis++) {
							const float back = Restore(
								Quantise(move[axis], channel.MoveLow[axis], channel.MoveSpan[axis], bits),
								channel.MoveLow[axis],
								channel.MoveSpan[axis],
								bits
							);
							square += (back - move[axis]) * (back - move[axis]);
						}
						price.Move[bits] = std::max(price.Move[bits], std::sqrt(square));
					}
			}
		}

		// Gives each channel the fewest bits whose own error is within `share`,
		// and stores the frames that way.
		void Pack(float share) {
			const auto fewest = [share](const auto &errors) {
				uint8_t bits = 0;
				while (bits < CompressedAnimation::MAXIMUM_BITS && errors[bits] > share)
					bits++;
				return bits;
			};
			for (size_t index = 0; index < Packed.Channels.size(); index++) {
				Packed.Channels[index].TurnBits = fewest(Prices[index].Turn);
				Packed.Channels[index].MoveBits = fewest(Prices[index].Move);
			}
			Packed.Arrange();
			uint64_t cursor = 0;
			const auto put = [&](uint32_t value, uint8_t bits) {
				uint32_t word = value << (cursor & 7u);
				for (uint64_t at = cursor >> 3u; word != 0; at++, word >>= 8u)
					Packed.Bits[at] |= static_cast<uint8_t>(word);
				cursor += bits;
			};
			for (uint32_t frame = 0; frame < Packed.Frames; frame++)
				for (size_t index = 0; index < Packed.Channels.size(); index++) {
					const Channel &channel = Packed.Channels[index];
					const CFrame &sample = Samples[index][frame];
					const std::array<float, 4> turn = TurnOf(sample);
					const std::array<float, 3> move{sample.Position.X, sample.Position.Y, sample.Position.Z};
					for (size_t axis = 0; axis < 4; axis++)
						if (axis != channel.Left)
							put(Quantise(
									turn[axis],
									channel.TurnLow[axis],
									channel.TurnSpan[axis],
									channel.TurnBits
								),
								channel.TurnBits);
					for (size_t axis = 0; axis < 3; axis++)
						put(Quantise(
								move[axis], channel.MoveLow[axis], channel.MoveSpan[axis], channel.MoveBits
							),
							channel.MoveBits);
				}
		}

		// Every stored frame, every source key and halfway between frames: where a
		// blend of two frames strays farthest.
		std::vector<float> Moments() const {
			std::set<float> times;
			for (const AnimationChannel &channel : Clip.Channels)
				for (const AnimationKeyframe &key : channel.Keys)
					times.insert(key.Time);
			for (uint32_t frame = 0; frame < Packed.Frames; frame++) {
				times.insert(Packed.TimeOf(frame));
				if (frame + 1 < Packed.Frames)
					times.insert(0.5f * (Packed.TimeOf(frame) + Packed.TimeOf(frame + 1)));
			}
			return {times.begin(), times.end()};
		}
	};

	void CompressedAnimation::Arrange() {
		FrameBits = 0;
		for (Channel &channel : Channels) {
			channel.Offset = FrameBits;
			FrameBits += channel.TurnBits * (channel.Left < 4 ? 3u : 4u) + channel.MoveBits * 3u;
		}
		Bits.assign((static_cast<uint64_t>(FrameBits) * Frames + 7u) / 8u + 4u, 0);
	}

	int CompressedAnimation::ChannelOf(uint16_t joint) const {
		const auto found = std::ranges::lower_bound(Channels, joint, {}, &Channel::Joint);
		return found != Channels.end() && found->Joint == joint ? static_cast<int>(found - Channels.begin())
																: -1;
	}

	core::CFrame CompressedAnimation::Decode(const Channel &channel, uint32_t frame) const {
		uint64_t cursor = static_cast<uint64_t>(frame) * FrameBits + channel.Offset;
		const auto take = [&](uint8_t bits) {
			const uint8_t *at = Bits.data() + (cursor >> 3u);
			// Assembled by hand so the bytes mean the same on every machine.
			const uint32_t word =
				uint32_t(at[0]) | uint32_t(at[1]) << 8u | uint32_t(at[2]) << 16u | uint32_t(at[3]) << 24u;
			const uint32_t value = (word >> (cursor & 7u)) & ((1u << bits) - 1u);
			cursor += bits;
			return value;
		};
		std::array<float, 4> turn{};
		for (size_t axis = 0; axis < 4; axis++)
			if (axis != channel.Left)
				turn[axis] = Restore(
					channel.TurnBits == 0 ? 0 : take(channel.TurnBits),
					channel.TurnLow[axis],
					channel.TurnSpan[axis],
					channel.TurnBits
				);
		std::array<float, 3> move{};
		for (size_t axis = 0; axis < 3; axis++)
			move[axis] = Restore(
				channel.MoveBits == 0 ? 0 : take(channel.MoveBits),
				channel.MoveLow[axis],
				channel.MoveSpan[axis],
				channel.MoveBits
			);
		return Assemble(turn, channel.Left, {move[0], move[1], move[2]});
	}

	core::CFrame CompressedAnimation::Sample(size_t channel, float time) const {
		const Channel &row = Channels[channel];
		if (Frames == 1 || !(time > 0.0f)) return Decode(row, 0);
		if (time >= Length) return Decode(row, Frames - 1);
		const uint32_t before = std::min(static_cast<uint32_t>(time / Step), Frames - 2);
		const float from = TimeOf(before), to = TimeOf(before + 1);
		return Decode(row, before)
			.Lerp(Decode(row, before + 1), std::clamp((time - from) / (to - from), 0.0f, 1.0f));
	}

	float CompressedAnimation::TimeOf(uint32_t frame) const {
		return frame + 1 >= Frames ? Length : Step * static_cast<float>(frame);
	}

	AnimationData CompressedAnimation::Expand() const {
		AnimationData data;
		data.Duration = Length;
		data.Markers = Markers;
		data.Curves = Curves;
		for (const Channel &channel : Channels) {
			AnimationChannel &keys = data.Channels.emplace_back();
			keys.Joint = channel.Joint;
			const uint32_t count = channel.TurnBits == 0 && channel.MoveBits == 0 ? 1 : Frames;
			keys.Keys.reserve(count);
			for (uint32_t frame = 0; frame < count; frame++)
				keys.Keys.push_back({frame == 0 ? 0.0f : TimeOf(frame), Decode(channel, frame)});
		}
		return data;
	}

	float CompressionError(
		std::span<const MeshJoint> rig,
		const AnimationData &clip,
		const CompressedAnimation &packed,
		float shell,
		std::span<const float> times
	) {
		std::vector<CFrame> offsets(rig.size()), source(rig.size()), stored(rig.size());
		float worst = 0.0f;
		for (const float time : times) {
			SampleOffsets(clip, time, offsets);
			PlaceJoints(rig, offsets, source);
			for (uint16_t joint = 0; joint < rig.size(); joint++) {
				const int channel = packed.ChannelOf(joint);
				offsets[joint] = channel < 0 ? CFrame{} : packed.Sample(static_cast<size_t>(channel), time);
			}
			PlaceJoints(rig, offsets, stored);
			for (size_t joint = 0; joint < rig.size(); joint++)
				worst = std::max(worst, Apart(source[joint], stored[joint], shell));
		}
		return worst;
	}

	bool CompressAnimation(
		std::span<const MeshJoint> rig,
		const AnimationData &clip,
		const CompressionSettings &settings,
		CompressedAnimation &out,
		std::string &error,
		float *worst
	) {
		const auto refuse = [&](std::string why) {
			error = std::move(why);
			return false;
		};
		if (!ValidRig(rig)) return refuse("the rig has no joints, too many, or a joint before its parent");
		if (!clip.IsValid()) return refuse("the clip is not valid");
		if (clip.Channels.back().Joint >= rig.size())
			return refuse("the clip drives a joint the rig does not have");
		if (!std::isfinite(settings.MaximumError) || settings.MaximumError <= 0.0f ||
			!std::isfinite(settings.ShellDistance) || settings.ShellDistance < 0.0f ||
			!std::isfinite(settings.SampleRate) || settings.SampleRate < 1.0f ||
			settings.SampleRate > FASTEST)
			return refuse("the compression settings are out of range");

		// The rate asked for, its doubles, and the one the source was keyed at: frames
		// that sit on the source's own keys lose nothing between them.
		std::set<float> rates{FASTEST, KeyRateOf(clip)};
		for (float rate = settings.SampleRate; rate < FASTEST; rate *= 2.0f)
			rates.insert(rate);
		rates.erase(rates.begin(), rates.lower_bound(settings.SampleRate));

		CompressionPass pass{rig, clip, settings, {}, {}, {}};
		for (const float rate : rates) {
			const double frames = std::ceil(double(clip.Duration) * rate - 1e-3) + 1.0;
			if (frames > CompressedAnimation::MAXIMUM_FRAMES ||
				frames * static_cast<double>(clip.Channels.size()) > Animation::MAXIMUM_KEYS)
				return refuse("the clip is too long to sample at the rate it needs");
			pass.Measure(std::max(2u, static_cast<uint32_t>(frames)), std::min(1.0f / rate, clip.Duration));
			const std::vector<float> times = pass.Moments();
			const auto measured = [&] {
				return CompressionError(rig, clip, pass.Packed, settings.ShellDistance, times);
			};
			// Every channel's prices are still endless, so this is the rate at its best.
			pass.Pack(0.0f);
			if (measured() <= settings.MaximumError) {
				pass.Appraise();
				// Errors add along a chain, so each channel is allowed a share. The
				// largest share that measures inside the bound is the smallest clip.
				float low = 0.0f, high = settings.MaximumError;
				for (int round = 0; round < 10; round++) {
					const float share = round == 0 ? high : 0.5f * (low + high);
					pass.Pack(share);
					(measured() <= settings.MaximumError ? low : high) = share;
					if (low == high) break;
				}
				pass.Pack(low);
				if (worst != nullptr) *worst = measured();
				out = std::move(pass.Packed);
				return true;
			}
		}
		return refuse("the clip moves too fast to stay inside the error asked for");
	}

	bool CompressedAnimation::Write(core::ByteWriter &writer) const {
		if (Frames == 0 || Channels.empty()) return false;
		writer.WriteUInt32(MAGIC);
		writer.WriteUInt16(VERSION);
		writer.WriteFloat(Length);
		writer.WriteUInt32(Frames);
		writer.WriteFloat(Step);
		writer.WriteUInt16(static_cast<uint16_t>(Channels.size()));
		for (const Channel &channel : Channels) {
			writer.WriteUInt16(channel.Joint);
			writer.WriteUInt8(channel.TurnBits);
			writer.WriteUInt8(channel.MoveBits);
			writer.WriteUInt8(channel.Left);
			for (size_t axis = 0; axis < 4; axis++) {
				if (axis == channel.Left) continue;
				writer.WriteFloat(channel.TurnLow[axis]);
				writer.WriteFloat(channel.TurnSpan[axis]);
			}
			for (size_t axis = 0; axis < 3; axis++) {
				writer.WriteFloat(channel.MoveLow[axis]);
				writer.WriteFloat(channel.MoveSpan[axis]);
			}
		}
		writer.WriteUInt32(static_cast<uint32_t>(Bits.size() - 4));
		writer.WriteRaw(Bits.data(), Bits.size() - 4);
		WriteTimeline(writer, Markers, Curves);
		return true;
	}

	bool CompressedAnimation::ReadBody(core::ByteReader &reader, CompressedAnimation &out) {
		if (reader.ReadUInt16() != VERSION) return false;
		CompressedAnimation read;
		read.Length = reader.ReadFloat();
		read.Frames = reader.ReadUInt32();
		read.Step = reader.ReadFloat();
		const uint16_t channels = reader.ReadUInt16();
		if (reader.Failed() || !std::isfinite(read.Length) || read.Length <= 0.0f || read.Frames < 2 ||
			read.Frames > MAXIMUM_FRAMES || !std::isfinite(read.Step) || read.Step <= 0.0f ||
			!(read.Step * static_cast<float>(read.Frames - 2) < read.Length) ||
			// The writer's last frame falls a thousandth of a step short at most.
			read.Length > read.Step * static_cast<float>(read.Frames - 1) * 1.01f || channels == 0 ||
			channels > Animation::MAXIMUM_CHANNELS)
			return false;
		uint64_t keys = 0;
		const auto range = [&](float &low, float &span) {
			low = reader.ReadFloat();
			span = reader.ReadFloat();
			return std::isfinite(low) && std::isfinite(span) && span >= 0.0f && std::isfinite(low + span);
		};
		for (uint16_t index = 0; index < channels; index++) {
			Channel channel;
			channel.Joint = reader.ReadUInt16();
			channel.TurnBits = reader.ReadUInt8();
			channel.MoveBits = reader.ReadUInt8();
			channel.Left = reader.ReadUInt8();
			if (reader.Failed() || channel.Joint >= Animation::MAXIMUM_JOINTS ||
				(index > 0 && channel.Joint <= read.Channels.back().Joint) ||
				channel.TurnBits > MAXIMUM_BITS || channel.MoveBits > MAXIMUM_BITS ||
				channel.Left > KEEPS_ALL)
				return false;
			for (size_t axis = 0; axis < 4; axis++) {
				if (axis == channel.Left) continue;
				float &low = channel.TurnLow[axis], &span = channel.TurnSpan[axis];
				if (!range(low, span) || low < -LARGEST_TURN || low + span > LARGEST_TURN) return false;
			}
			for (size_t axis = 0; axis < 3; axis++)
				if (!range(channel.MoveLow[axis], channel.MoveSpan[axis])) return false;
			keys += channel.TurnBits > 0 || channel.MoveBits > 0 ? read.Frames : 1u;
			read.Channels.push_back(channel);
		}
		const uint32_t stored = reader.ReadUInt32();
		uint64_t frameBits = 0;
		for (const Channel &channel : read.Channels)
			frameBits += channel.TurnBits * (channel.Left < 4 ? 3u : 4u) + channel.MoveBits * 3u;
		if (reader.Failed() || keys > Animation::MAXIMUM_KEYS ||
			stored != (frameBits * read.Frames + 7u) / 8u || stored > reader.Remaining())
			return false;
		read.Arrange();
		if (!reader.ReadRaw(read.Bits.data(), stored) ||
			ReadTimeline(reader, read.Markers, read.Curves) != AnimationReadError::None ||
			!ValidTimeline(read.Length, read.Markers, read.Curves))
			return false;
		out = std::move(read);
		return true;
	}

	PlayableClip::PlayableClip(CompressedAnimation packed) : Packed(std::move(packed)) {
		Keys.Duration = Packed.Duration();
		Keys.Markers = Packed.Markers;
		Keys.Curves = Packed.Curves;
	}

	bool PlayableClip::Read(core::ByteReader &reader, PlayableClip &out) {
		core::ByteReader ahead = reader;
		if (ahead.ReadUInt32() == CompressedAnimation::MAGIC) {
			CompressedAnimation packed;
			if (!CompressedAnimation::ReadBody(ahead, packed)) return false;
			reader = ahead;
			out = PlayableClip(std::move(packed));
			return true;
		}
		AnimationData data;
		if (!Animation::Read(reader, data)) return false;
		out = PlayableClip(std::move(data));
		return true;
	}

	bool PlayableClip::SampleJoint(uint16_t joint, float time, core::CFrame &out) const {
		if (Compressed()) {
			const int channel = Packed.ChannelOf(joint);
			if (channel < 0) return false;
			out = Packed.Sample(static_cast<size_t>(channel), time);
			return true;
		}
		const AnimationChannel *channel = ChannelOf(Keys, joint);
		if (channel == nullptr) return false;
		out = SampleChannel(*channel, time);
		return true;
	}
}

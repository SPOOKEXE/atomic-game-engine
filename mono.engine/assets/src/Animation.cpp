#include "AnimationTimeline.hpp"

#include <engine/assets/Animation.hpp>
#include <engine/assets/CompressedAnimation.hpp>

#include <cmath>

namespace engine::assets {
	namespace {
		constexpr uint64_t KEY_BYTES = 8u * sizeof(float);

		bool Finite(const core::CFrame &frame) {
			const float rotationSquare =
				frame.QuaternionX * frame.QuaternionX + frame.QuaternionY * frame.QuaternionY +
				frame.QuaternionZ * frame.QuaternionZ + frame.QuaternionW * frame.QuaternionW;
			return std::isfinite(frame.Position.X) && std::isfinite(frame.Position.Y) &&
				   std::isfinite(frame.Position.Z) && std::isfinite(frame.QuaternionX) &&
				   std::isfinite(frame.QuaternionY) && std::isfinite(frame.QuaternionZ) &&
				   std::isfinite(frame.QuaternionW) && std::abs(rotationSquare - 1.0f) <= 0.01f;
		}

		void WriteFrame(core::ByteWriter &writer, const core::CFrame &frame) {
			writer.WriteFloat(frame.Position.X);
			writer.WriteFloat(frame.Position.Y);
			writer.WriteFloat(frame.Position.Z);
			writer.WriteFloat(frame.QuaternionX);
			writer.WriteFloat(frame.QuaternionY);
			writer.WriteFloat(frame.QuaternionZ);
			writer.WriteFloat(frame.QuaternionW);
		}

		core::CFrame ReadFrame(core::ByteReader &reader) {
			core::CFrame frame;
			frame.Position.X = reader.ReadFloat();
			frame.Position.Y = reader.ReadFloat();
			frame.Position.Z = reader.ReadFloat();
			frame.QuaternionX = reader.ReadFloat();
			frame.QuaternionY = reader.ReadFloat();
			frame.QuaternionZ = reader.ReadFloat();
			frame.QuaternionW = reader.ReadFloat();
			return frame;
		}

		bool ValidName(std::string_view name) {
			return !name.empty() && name.size() <= Animation::MAXIMUM_NAME_BYTES;
		}

		bool ValidMarkers(float duration, const std::vector<AnimationMarker> &markers) {
			if (markers.size() > Animation::MAXIMUM_MARKERS) {
				return false;
			}
			float previousTime = 0.0f;
			for (const AnimationMarker &marker : markers) {
				if (!ValidName(marker.Name) || !std::isfinite(marker.Time) || marker.Time < 0.0f ||
					marker.Time > duration || marker.Time < previousTime) {
					return false;
				}
				previousTime = marker.Time;
			}
			return true;
		}

		bool ValidCurves(float duration, const std::vector<AnimationCurve> &curves) {
			if (curves.size() > Animation::MAXIMUM_CURVES) {
				return false;
			}
			for (size_t index = 0; index < curves.size(); index++) {
				const AnimationCurve &curve = curves[index];
				if (!ValidName(curve.Name) || curve.Keys.empty() ||
					curve.Keys.size() > Animation::MAXIMUM_CURVE_KEYS) {
					return false;
				}
				for (size_t other = 0; other < index; other++) {
					if (curves[other].Name == curve.Name) {
						return false;
					}
				}
				float previousTime = -1.0f;
				for (const AnimationCurveKey &key : curve.Keys) {
					if (!std::isfinite(key.Time) || !std::isfinite(key.Value) || key.Time < 0.0f ||
						key.Time > duration || key.Time <= previousTime) {
						return false;
					}
					previousTime = key.Time;
				}
			}
			return true;
		}
	}

	AnimationReadError ReadTimeline(
		core::ByteReader &reader, std::vector<AnimationMarker> &markers, std::vector<AnimationCurve> &curves
	) {
		const uint32_t markerCount = reader.ReadUInt32();
		if (reader.Failed()) {
			return AnimationReadError::Truncated;
		}
		if (markerCount > Animation::MAXIMUM_MARKERS) {
			return AnimationReadError::MarkerCount;
		}
		markers.resize(markerCount);
		for (AnimationMarker &marker : markers) {
			const std::string_view name = reader.ReadString();
			marker.Time = reader.ReadFloat();
			if (reader.Failed()) {
				return AnimationReadError::Truncated;
			}
			if (!ValidName(name)) {
				return AnimationReadError::MarkerName;
			}
			marker.Name.assign(name);
		}

		const uint32_t curveCount = reader.ReadUInt32();
		if (reader.Failed()) {
			return AnimationReadError::Truncated;
		}
		if (curveCount > Animation::MAXIMUM_CURVES) {
			return AnimationReadError::CurveCount;
		}
		curves.resize(curveCount);
		for (AnimationCurve &curve : curves) {
			const std::string_view name = reader.ReadString();
			const uint32_t keyCount = reader.ReadUInt32();
			if (reader.Failed()) {
				return AnimationReadError::Truncated;
			}
			if (!ValidName(name)) {
				return AnimationReadError::CurveName;
			}
			if (keyCount == 0 || keyCount > Animation::MAXIMUM_CURVE_KEYS) {
				return AnimationReadError::KeyCount;
			}
			if (static_cast<uint64_t>(keyCount) * 2u * sizeof(float) > reader.Remaining()) {
				return AnimationReadError::Truncated;
			}
			curve.Name.assign(name);
			curve.Keys.resize(keyCount);
			for (AnimationCurveKey &key : curve.Keys) {
				key.Time = reader.ReadFloat();
				key.Value = reader.ReadFloat();
			}
		}
		return AnimationReadError::None;
	}

	void WriteTimeline(
		core::ByteWriter &writer,
		const std::vector<AnimationMarker> &markers,
		const std::vector<AnimationCurve> &curves
	) {
		writer.WriteUInt32(static_cast<uint32_t>(markers.size()));
		for (const AnimationMarker &marker : markers) {
			writer.WriteString(marker.Name);
			writer.WriteFloat(marker.Time);
		}
		writer.WriteUInt32(static_cast<uint32_t>(curves.size()));
		for (const AnimationCurve &curve : curves) {
			writer.WriteString(curve.Name);
			writer.WriteUInt32(static_cast<uint32_t>(curve.Keys.size()));
			for (const AnimationCurveKey &key : curve.Keys) {
				writer.WriteFloat(key.Time);
				writer.WriteFloat(key.Value);
			}
		}
	}

	bool ValidTimeline(
		float duration, const std::vector<AnimationMarker> &markers, const std::vector<AnimationCurve> &curves
	) {
		return ValidMarkers(duration, markers) && ValidCurves(duration, curves);
	}

	const char *Describe(AnimationReadError error) {
		switch (error) {
		case AnimationReadError::None:
			return "None";
		case AnimationReadError::BadMagic:
			return "BadMagic";
		case AnimationReadError::UnsupportedVersion:
			return "UnsupportedVersion";
		case AnimationReadError::Truncated:
			return "Truncated";
		case AnimationReadError::ChannelCount:
			return "ChannelCount";
		case AnimationReadError::KeyCount:
			return "KeyCount";
		case AnimationReadError::MarkerCount:
			return "MarkerCount";
		case AnimationReadError::MarkerName:
			return "MarkerName";
		case AnimationReadError::CurveCount:
			return "CurveCount";
		case AnimationReadError::CurveName:
			return "CurveName";
		case AnimationReadError::InvalidClip:
			return "InvalidClip";
		}
		return "InvalidClip";
	}

	bool AnimationData::IsValid() const {
		if (!std::isfinite(Duration) || Duration <= 0.0f || Channels.empty() ||
			Channels.size() > Animation::MAXIMUM_CHANNELS) {
			return false;
		}

		uint64_t keyCount = 0;
		uint16_t previousJoint = 0;
		bool firstChannel = true;
		for (const AnimationChannel &channel : Channels) {
			if (channel.Joint >= Animation::MAXIMUM_JOINTS || channel.Keys.empty() ||
				channel.Keys.size() > Animation::MAXIMUM_KEYS_PER_CHANNEL ||
				(!firstChannel && channel.Joint <= previousJoint)) {
				return false;
			}
			firstChannel = false;
			previousJoint = channel.Joint;
			keyCount += channel.Keys.size();
			if (keyCount > Animation::MAXIMUM_KEYS) {
				return false;
			}

			float previousTime = -1.0f;
			for (const AnimationKeyframe &key : channel.Keys) {
				if (!std::isfinite(key.Time) || key.Time < 0.0f || key.Time > Duration ||
					key.Time <= previousTime || !Finite(key.Transform)) {
					return false;
				}
				previousTime = key.Time;
			}
		}
		return ValidTimeline(Duration, Markers, Curves);
	}

	bool Animation::Write(core::ByteWriter &writer, const AnimationData &data) {
		if (!data.IsValid()) {
			return false;
		}

		writer.WriteUInt32(MAGIC);
		writer.WriteUInt16(VERSION);
		writer.WriteFloat(data.Duration);
		writer.WriteUInt32(static_cast<uint32_t>(data.Channels.size()));
		for (const AnimationChannel &channel : data.Channels) {
			writer.WriteUInt16(channel.Joint);
			writer.WriteUInt32(static_cast<uint32_t>(channel.Keys.size()));
			for (const AnimationKeyframe &key : channel.Keys) {
				writer.WriteFloat(key.Time);
				WriteFrame(writer, key.Transform);
			}
		}
		WriteTimeline(writer, data.Markers, data.Curves);
		return true;
	}

	bool Animation::Read(core::ByteReader &reader, AnimationData &out) {
		return ReadChecked(reader, out) == AnimationReadError::None;
	}

	AnimationReadError Animation::ReadChecked(core::ByteReader &reader, AnimationData &out) {
		const uint32_t magic = reader.ReadUInt32();
		if (magic == CompressedAnimation::MAGIC) {
			CompressedAnimation packed;
			if (!CompressedAnimation::ReadBody(reader, packed)) {
				return reader.Failed() ? AnimationReadError::Truncated : AnimationReadError::InvalidClip;
			}
			AnimationData expanded = packed.Expand();
			if (!expanded.IsValid()) {
				return AnimationReadError::InvalidClip;
			}
			out = std::move(expanded);
			return AnimationReadError::None;
		}
		if (magic != MAGIC) {
			return AnimationReadError::BadMagic;
		}
		const uint16_t version = reader.ReadUInt16();
		if (reader.Failed()) {
			return AnimationReadError::Truncated;
		}
		if (version < MINIMUM_VERSION || version > VERSION) {
			return AnimationReadError::UnsupportedVersion;
		}
		AnimationData parsed;
		parsed.Duration = reader.ReadFloat();
		const uint32_t channelCount = reader.ReadUInt32();
		if (reader.Failed()) {
			return AnimationReadError::Truncated;
		}
		if (channelCount == 0 || channelCount > MAXIMUM_CHANNELS) {
			return AnimationReadError::ChannelCount;
		}

		parsed.Channels.reserve(channelCount);
		uint64_t totalKeys = 0;
		for (uint32_t index = 0; index < channelCount; index++) {
			AnimationChannel channel;
			channel.Joint = reader.ReadUInt16();
			const uint32_t keyCount = reader.ReadUInt32();
			totalKeys += keyCount;
			if (reader.Failed()) {
				return AnimationReadError::Truncated;
			}
			if (keyCount == 0 || keyCount > MAXIMUM_KEYS_PER_CHANNEL || totalKeys > MAXIMUM_KEYS) {
				return AnimationReadError::KeyCount;
			}
			if (static_cast<uint64_t>(keyCount) * KEY_BYTES > reader.Remaining()) {
				return AnimationReadError::Truncated;
			}
			channel.Keys.resize(keyCount);
			for (AnimationKeyframe &key : channel.Keys) {
				key.Time = reader.ReadFloat();
				key.Transform = ReadFrame(reader);
			}
			parsed.Channels.push_back(std::move(channel));
		}
		if (version >= 2) {
			if (const AnimationReadError error = ReadTimeline(reader, parsed.Markers, parsed.Curves);
				error != AnimationReadError::None) {
				return error;
			}
		}
		if (reader.Failed()) {
			return AnimationReadError::Truncated;
		}
		if (!parsed.IsValid()) {
			return AnimationReadError::InvalidClip;
		}
		out = std::move(parsed);
		return AnimationReadError::None;
	}
}

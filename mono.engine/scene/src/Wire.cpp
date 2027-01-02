#include <engine/core/Bytes.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Wire.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace engine::scene {

	namespace {
		// Codes per unit, for each grid.
		//
		// **Every one of the position and velocity ones is a whole number over a
		// power of two, so it is exact in a float and so is the division that undoes it.** That is the
		// property the decode side needs: both machines have to land on the
		// same value from the same code, and one correctly-rounded division by
		// a constant does, where a chain of arithmetic would only nearly.
		constexpr float POSITION_SCALE = 1.0f / WIRE_POSITION_STEP_METRES;
		constexpr float LINEAR_SCALE =
			static_cast<float>(WIRE_STEPS) / WIRE_LINEAR_HALF_EXTENT_METRES_PER_SECOND;
		constexpr float ANGULAR_SCALE =
			static_cast<float>(WIRE_STEPS) / WIRE_ANGULAR_HALF_EXTENT_RADIANS_PER_SECOND;
		constexpr float ROTATION_SCALE = static_cast<float>(WIRE_ROTATION_STEPS) / WIRE_ROTATION_LIMIT;

		// Ten bits per sent quaternion component, and the bias that makes the
		// signed range fit an unsigned field.
		constexpr uint32_t ROTATION_BITS = 10;
		constexpr uint32_t ROTATION_MASK = (1u << ROTATION_BITS) - 1u;

		// The wire form is fixed width, so the header's byte counts are a
		// promise `Authority` sizes messages against rather than a description.
		static_assert(WIRE_TRANSFORM_BYTES == 3 * sizeof(int16_t) + sizeof(uint32_t));
		static_assert(WIRE_MOTION_BYTES == 6 * sizeof(int16_t));

		// The first axis code of a wide position. `Encode` never makes it.
		constexpr int16_t WIDE_POSITION = INT16_MIN;
		static_assert(WIRE_STEPS < -static_cast<int32_t>(WIDE_POSITION));
		static_assert(WIRE_TRANSFORM_WIDE_BYTES == sizeof(int16_t) + 3 * sizeof(float) + sizeof(uint32_t));

		// The rotation word of a wide pose whose rotation follows as four floats.
		// `PackRotation` never makes it: its highest component code is 1022.
		constexpr uint32_t WIDE_ROTATION = UINT32_MAX;
		static_assert(2 * WIRE_ROTATION_STEPS < static_cast<int32_t>(ROTATION_MASK));
		static_assert(WIRE_TRANSFORM_EXACT_BYTES == WIRE_TRANSFORM_WIDE_BYTES + 4 * sizeof(float));

		// One axis, onto the grid.
		//
		// **Clamped rather than wrapped**: a speed past its grid is the fastest
		// the grid holds and never one the other way.
		//
		// A non-finite input returns the origin. It is a bug upstream either
		// way, but `std::lround` of a NaN produces an unspecified value and a
		// wild code is a worse way to find out than a value at zero.
		//
		// **The scaling is done in double, and that is worth a line.** A
		// coordinate near the far edge times the scale is a number around
		// 32768, where a float's spacing is a quarter of a code - so a float
		// multiply here rounds to the wrong code often enough to push the worst
		// case measurably past half a step, and the stated bound would have
		// needed an apology in it. The decode stays in float, because that is
		// the half both machines have to agree on and a single division is
		// correctly rounded.
		int16_t Encode(float value, float scale) {
			if (!std::isfinite(value)) {
				return 0;
			}

			const auto limit = static_cast<double>(WIRE_STEPS);
			const double scaled = static_cast<double>(value) * static_cast<double>(scale);
			return static_cast<int16_t>(std::lround(std::clamp(scaled, -limit, limit)));
		}

		// One axis, back off it.
		//
		// **The code is clamped here too, and that is not belt and braces.**
		// The encoder never emits -32768, so a decode that trusted its input
		// would hand back a value a step outside the grid.
		float Decode(int16_t code, float scale) {
			return static_cast<float>(std::clamp<int32_t>(code, -WIRE_STEPS, WIRE_STEPS)) / scale;
		}

		// A unit quaternion as smallest-three: which component was dropped, and
		// the other three.
		//
		// The largest is dropped because it is the one whose recovery from unit
		// length is best conditioned - it is at least a half, so the division
		// that recovers it cannot amplify the other three's error. Ties go to
		// the lowest index, which is arbitrary and, more importantly, the same
		// arbitrary answer every time: two runs of one server must produce the
		// same bytes.
		uint32_t PackRotation(const core::CFrame &frame) {
			const float components[4] = {
				frame.QuaternionX, frame.QuaternionY, frame.QuaternionZ, frame.QuaternionW
			};

			uint32_t largest = 0;
			for (uint32_t index = 1; index < 4; index++) {
				if (std::abs(components[index]) > std::abs(components[largest])) {
					largest = index;
				}
			}

			// **q and -q are the same rotation**, so the whole quaternion is
			// negated when the dropped component is negative. That is what lets
			// the dropped one be recovered as a positive square root and its
			// sign never be sent - the bit the two-bit index is paid for with.
			const float sign = components[largest] < 0.0f ? -1.0f : 1.0f;

			uint32_t packed = largest << (32u - 2u);
			uint32_t shift = 0;
			for (uint32_t index = 0; index < 4; index++) {
				if (index == largest) {
					continue;
				}

				const auto limit = static_cast<double>(WIRE_ROTATION_STEPS);
				const double scaled =
					static_cast<double>(components[index] * sign) * static_cast<double>(ROTATION_SCALE);
				const auto code = static_cast<int32_t>(std::lround(std::clamp(scaled, -limit, limit)));
				packed |= (static_cast<uint32_t>(code + WIRE_ROTATION_STEPS) & ROTATION_MASK) << shift;
				shift += ROTATION_BITS;
			}
			return packed;
		}

		// The rotation back out, as a unit quaternion for every one of the four
		// billion words that could arrive.
		//
		// The normalise at the end is not tidying. `1 - s` is clamped at zero,
		// so a word no encoder would have produced - three components that do
		// not fit inside one rotation - still decodes to something, and without
		// the normalise that something is a quaternion of length up to 1.23
		// that every consumer downstream would treat as a rotation. The length
		// is provably at least one, so there is no zero to guard.
		void UnpackRotation(uint32_t packed, core::CFrame &frame) {
			const uint32_t largest = packed >> (32u - 2u);

			float components[4] = {0.0f, 0.0f, 0.0f, 0.0f};
			float sum = 0.0f;
			uint32_t shift = 0;
			for (uint32_t index = 0; index < 4; index++) {
				if (index == largest) {
					continue;
				}

				const auto biased = static_cast<int32_t>((packed >> shift) & ROTATION_MASK);
				const int32_t code =
					std::clamp(biased - WIRE_ROTATION_STEPS, -WIRE_ROTATION_STEPS, WIRE_ROTATION_STEPS);
				shift += ROTATION_BITS;

				components[index] = static_cast<float>(code) / ROTATION_SCALE;
				sum += components[index] * components[index];
			}

			components[largest] = std::sqrt(std::max(0.0f, 1.0f - sum));

			const float length = std::sqrt(
				components[0] * components[0] + components[1] * components[1] +
				components[2] * components[2] + components[3] * components[3]
			);

			frame.QuaternionX = components[0] / length;
			frame.QuaternionY = components[1] / length;
			frame.QuaternionZ = components[2] / length;
			frame.QuaternionW = components[3] / length;
		}

		bool OnGrid(const core::Vector3 &position) {
			const auto inside = [](float value) {
				// A value that is not finite is written as zero, which is on it.
				return !std::isfinite(value) || std::abs(value) <= WIRE_POSITION_HALF_EXTENT_METRES;
			};
			return inside(position.X) && inside(position.Y) && inside(position.Z);
		}

		// Whether somebody chose a coordinate and no simulation came to it: whole
		// thousandths of a metre, or 512ths for what is laid out in binary steps.
		bool IsChosen(float value) {
			if (!std::isfinite(value)) return false;
			const double exact = value;
			const double steps = exact * 512.0;
			return steps == std::floor(steps) ||
				   static_cast<float>(std::round(exact * 1000.0) / 1000.0) == value;
		}

		// Whether a part stands where somebody put it and between the steps of the grid.
		// One that is turned to an angle its four bytes only come near may be turning, and
		// would be sent long each tick.
		bool WantsExact(const Transform &transform) {
			const core::Vector3 &at = transform.Frame.Position;
			if (!IsChosen(at.X) || !IsChosen(at.Y) || !IsChosen(at.Z)) return false;
			const auto onStep = [](float value) {
				return Decode(Encode(value, POSITION_SCALE), POSITION_SCALE) == value;
			};
			if (onStep(at.X) && onStep(at.Y) && onStep(at.Z)) return false;
			core::CFrame held;
			UnpackRotation(PackRotation(transform.Frame), held);
			const core::CFrame &frame = transform.Frame;
			const float along = held.QuaternionX * frame.QuaternionX + held.QuaternionY * frame.QuaternionY +
								held.QuaternionZ * frame.QuaternionZ + held.QuaternionW * frame.QuaternionW;
			// `q` and `-q` are one rotation.
			const float sign = along < 0.0f ? -1.0f : 1.0f;
			constexpr float SAME = 1e-6f;
			return std::abs(held.QuaternionX * sign - frame.QuaternionX) <= SAME &&
				   std::abs(held.QuaternionY * sign - frame.QuaternionY) <= SAME &&
				   std::abs(held.QuaternionZ * sign - frame.QuaternionZ) <= SAME &&
				   std::abs(held.QuaternionW * sign - frame.QuaternionW) <= SAME;
		}

		// One axis of a wide position, for either end.
		float WideAxis(float value) {
			if (!std::isfinite(value)) return 0.0f;
			return std::clamp(value, -WIRE_POSITION_LIMIT_METRES, WIRE_POSITION_LIMIT_METRES);
		}

		void WriteGridPosition(core::ByteWriter &writer, const core::Vector3 &at) {
			writer.WriteInt16(Encode(at.X, POSITION_SCALE));
			writer.WriteInt16(Encode(at.Y, POSITION_SCALE));
			writer.WriteInt16(Encode(at.Z, POSITION_SCALE));
		}

		void WriteWidePosition(core::ByteWriter &writer, const core::Vector3 &at) {
			writer.WriteInt16(WIDE_POSITION);
			writer.WriteFloat(WideAxis(at.X));
			writer.WriteFloat(WideAxis(at.Y));
			writer.WriteFloat(WideAxis(at.Z));
		}

		void WriteTransforms(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *transforms = static_cast<const Transform *>(source);
			for (size_t index = 0; index < count; index++) {
				const core::CFrame &frame = transforms[index].Frame;
				if (OnGrid(frame.Position) && !WantsExact(transforms[index]))
					WriteGridPosition(writer, frame.Position);
				else
					WriteWidePosition(writer, frame.Position);
				writer.WriteUInt32(PackRotation(frame));
			}
		}

		// Whether four components are a rotation a peer may set: finite, and as near to unit
		// length as arithmetic leaves one.
		bool IsRotation(const core::CFrame &frame) {
			const double length = static_cast<double>(frame.QuaternionX) * frame.QuaternionX +
								  static_cast<double>(frame.QuaternionY) * frame.QuaternionY +
								  static_cast<double>(frame.QuaternionZ) * frame.QuaternionZ +
								  static_cast<double>(frame.QuaternionW) * frame.QuaternionW;
			return std::abs(length - 1.0) <= 1e-3;
		}

		// Writes each value in the fewest bytes that lose nothing.
		void WriteTransformsExact(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *transforms = static_cast<const Transform *>(source);
			for (size_t index = 0; index < count; index++) {
				const core::CFrame &frame = transforms[index].Frame;
				const uint32_t packed = PackRotation(frame);
				core::CFrame held;
				UnpackRotation(packed, held);
				const bool turned =
					IsRotation(frame) &&
					(held.QuaternionX != frame.QuaternionX || held.QuaternionY != frame.QuaternionY ||
					 held.QuaternionZ != frame.QuaternionZ || held.QuaternionW != frame.QuaternionW);
				const auto onStep = [](float value) {
					return Decode(Encode(value, POSITION_SCALE), POSITION_SCALE) == value;
				};
				const core::Vector3 &at = frame.Position;
				if (!turned && onStep(at.X) && onStep(at.Y) && onStep(at.Z))
					WriteGridPosition(writer, at);
				else
					WriteWidePosition(writer, at);
				writer.WriteUInt32(turned ? WIDE_ROTATION : packed);
				if (!turned) continue;
				writer.WriteFloat(frame.QuaternionX);
				writer.WriteFloat(frame.QuaternionY);
				writer.WriteFloat(frame.QuaternionZ);
				writer.WriteFloat(frame.QuaternionW);
			}
		}

		void ReadTransforms(core::ByteReader &reader, void *destination, size_t count) {
			auto *transforms = static_cast<Transform *>(destination);
			for (size_t index = 0; index < count; index++) {
				core::CFrame &frame = transforms[index].Frame;
				const int16_t first = reader.ReadInt16();
				if (first != WIDE_POSITION) {
					frame.Position.X = Decode(first, POSITION_SCALE);
					frame.Position.Y = Decode(reader.ReadInt16(), POSITION_SCALE);
					frame.Position.Z = Decode(reader.ReadInt16(), POSITION_SCALE);
				} else {
					frame.Position.X = WideAxis(reader.ReadFloat());
					frame.Position.Y = WideAxis(reader.ReadFloat());
					frame.Position.Z = WideAxis(reader.ReadFloat());
				}
				const uint32_t packed = reader.ReadUInt32();
				if (first != WIDE_POSITION || packed != WIDE_ROTATION) {
					UnpackRotation(packed, frame);
					continue;
				}
				frame.QuaternionX = reader.ReadFloat();
				frame.QuaternionY = reader.ReadFloat();
				frame.QuaternionZ = reader.ReadFloat();
				frame.QuaternionW = reader.ReadFloat();
				if (IsRotation(frame)) continue;
				frame.QuaternionX = frame.QuaternionY = frame.QuaternionZ = 0.0f;
				frame.QuaternionW = 1.0f;
			}
		}

		void WriteMotions(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *motions = static_cast<const Motion *>(source);
			for (size_t index = 0; index < count; index++) {
				const Motion &motion = motions[index];
				writer.WriteInt16(Encode(motion.Linear.X, LINEAR_SCALE));
				writer.WriteInt16(Encode(motion.Linear.Y, LINEAR_SCALE));
				writer.WriteInt16(Encode(motion.Linear.Z, LINEAR_SCALE));
				writer.WriteInt16(Encode(motion.Angular.X, ANGULAR_SCALE));
				writer.WriteInt16(Encode(motion.Angular.Y, ANGULAR_SCALE));
				writer.WriteInt16(Encode(motion.Angular.Z, ANGULAR_SCALE));
			}
		}

		void ReadMotions(core::ByteReader &reader, void *destination, size_t count) {
			auto *motions = static_cast<Motion *>(destination);
			for (size_t index = 0; index < count; index++) {
				Motion &motion = motions[index];
				motion.Linear.X = Decode(reader.ReadInt16(), LINEAR_SCALE);
				motion.Linear.Y = Decode(reader.ReadInt16(), LINEAR_SCALE);
				motion.Linear.Z = Decode(reader.ReadInt16(), LINEAR_SCALE);
				motion.Angular.X = Decode(reader.ReadInt16(), ANGULAR_SCALE);
				motion.Angular.Y = Decode(reader.ReadInt16(), ANGULAR_SCALE);
				motion.Angular.Z = Decode(reader.ReadInt16(), ANGULAR_SCALE);
			}
		}
	}

	namespace {
		static_assert(WIRE_ATTACHMENT_BYTES == sizeof(core::CFrame));

		void WriteAttachments(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *points = static_cast<const Attachment *>(source);
			for (size_t index = 0; index < count; index++)
				writer.WriteRaw(&points[index].Frame, sizeof(core::CFrame));
		}

		void ReadAttachments(core::ByteReader &reader, void *destination, size_t count) {
			auto *points = static_cast<Attachment *>(destination);
			for (size_t index = 0; index < count; index++) {
				if (!reader.ReadRaw(&points[index].Frame, sizeof(core::CFrame))) return;
			}
		}
	}

	ecs::WireFormat TransformWire() {
		return ecs::WireFormat{WriteTransforms, ReadTransforms, WIRE_TRANSFORM_BYTES, WriteTransformsExact};
	}

	ecs::WireFormat MotionWire() {
		return ecs::WireFormat{WriteMotions, ReadMotions, WIRE_MOTION_BYTES};
	}

	ecs::WireFormat AttachmentWire() {
		return ecs::WireFormat{WriteAttachments, ReadAttachments, WIRE_ATTACHMENT_BYTES};
	}
}

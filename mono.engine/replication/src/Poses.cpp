#include <engine/replication/Poses.hpp>

#include <algorithm>
#include <cstring>

namespace engine::replication {

	namespace {
		constexpr size_t AXES = 3;
		constexpr size_t ROTATION_AT = AXES * sizeof(int16_t);

		constexpr uint8_t KIND_MASK = 0x03;
		constexpr uint8_t ROTATION_BIT = 0x04;
		constexpr uint8_t WIDE_BIT = 0x08;
		constexpr uint8_t AGE_SHIFT = 4;

		// How far past the end of the table one binding may reach.
		constexpr size_t MAXIMUM_POSE_GROWTH = 4096;

		int32_t Axis(const PoseCode &code, size_t axis) {
			const auto low = static_cast<uint16_t>(code[axis * 2]);
			const auto high = static_cast<uint16_t>(code[axis * 2 + 1]);
			return static_cast<int16_t>(static_cast<uint16_t>(low | (high << 8)));
		}

		void SetAxis(PoseCode &code, size_t axis, int32_t value) {
			const auto bits = static_cast<uint16_t>(static_cast<int16_t>(value));
			code[axis * 2] = static_cast<std::byte>(bits & 0xFF);
			code[axis * 2 + 1] = static_cast<std::byte>(bits >> 8);
		}

		bool SameRotation(const PoseCode &left, const PoseCode &right) {
			return std::memcmp(left.data() + ROTATION_AT, right.data() + ROTATION_AT, sizeof(uint32_t)) == 0;
		}

		void WriteSlot(core::ByteWriter &writer, uint32_t slot) {
			while (slot >= 0x80) {
				writer.WriteUInt8(static_cast<uint8_t>(slot | 0x80));
				slot >>= 7;
			}
			writer.WriteUInt8(static_cast<uint8_t>(slot));
		}

		// Three bytes cover every slot below `MAXIMUM_POSE_SLOTS`.
		bool ReadSlot(core::ByteReader &reader, uint32_t &slot) {
			slot = 0;
			for (uint32_t shift = 0; shift < 21; shift += 7) {
				const uint8_t byte = reader.ReadUInt8();
				if (reader.Failed()) return false;
				slot |= static_cast<uint32_t>(byte & 0x7F) << shift;
				if ((byte & 0x80) == 0) return slot < MAXIMUM_POSE_SLOTS;
			}
			return false;
		}
	}

	PoseKind WritePose(
		core::ByteWriter &writer,
		uint32_t slot,
		const PoseCode &code,
		const PoseCode *baseline,
		uint64_t age,
		ecs::Entity bind
	) {
		WriteSlot(writer, slot);
		if (bind != ecs::NULL_ENTITY) {
			writer.WriteUInt8(static_cast<uint8_t>(PoseKind::Bind));
			writer.WriteUInt64(bind.Id);
			writer.WriteRaw(code.data(), code.size());
			return PoseKind::Bind;
		}

		if (baseline == nullptr || age > POSE_MAXIMUM_AGE) {
			writer.WriteUInt8(static_cast<uint8_t>(PoseKind::Full));
			writer.WriteRaw(code.data(), code.size());
			return PoseKind::Full;
		}

		const auto ageBits = static_cast<uint8_t>(age << AGE_SHIFT);
		if (code == *baseline) {
			writer.WriteUInt8(static_cast<uint8_t>(static_cast<uint8_t>(PoseKind::Same) | ageBits));
			return PoseKind::Same;
		}

		// A difference of two int16 codes always fits an int16 only when it is
		// in range, and a teleport across most of the world is not.
		std::array<int32_t, AXES> step{};
		bool narrow = true;
		for (size_t axis = 0; axis < AXES; axis++) {
			step[axis] = Axis(code, axis) - Axis(*baseline, axis);
			if (step[axis] < INT16_MIN || step[axis] > INT16_MAX) {
				writer.WriteUInt8(static_cast<uint8_t>(PoseKind::Full));
				writer.WriteRaw(code.data(), code.size());
				return PoseKind::Full;
			}
			narrow = narrow && step[axis] >= INT8_MIN && step[axis] <= INT8_MAX;
		}

		const bool rotated = !SameRotation(code, *baseline);
		uint8_t header = static_cast<uint8_t>(PoseKind::Delta) | ageBits;
		if (rotated) header |= ROTATION_BIT;
		if (!narrow) header |= WIDE_BIT;
		writer.WriteUInt8(header);
		for (size_t axis = 0; axis < AXES; axis++) {
			if (narrow)
				writer.WriteInt8(static_cast<int8_t>(step[axis]));
			else
				writer.WriteInt16(static_cast<int16_t>(step[axis]));
		}
		if (rotated) writer.WriteRaw(code.data() + ROTATION_AT, sizeof(uint32_t));
		return PoseKind::Delta;
	}

	bool PoseSlots::Read(
		std::span<const std::byte> bytes,
		uint32_t count,
		uint64_t revision,
		std::vector<ecs::Entity> &entities,
		std::vector<std::byte> &codes,
		size_t &missed
	) {
		core::ByteReader reader(bytes);
		for (uint32_t entry = 0; entry < count; entry++) {
			uint32_t index = 0;
			if (!ReadSlot(reader, index)) return false;
			const uint8_t header = reader.ReadUInt8();
			if (reader.Failed()) return false;
			const auto kind = static_cast<PoseKind>(header & KIND_MASK);

			PoseCode code{};
			ecs::Entity bound;
			const PoseCode *baseline = nullptr;
			if (kind == PoseKind::Bind) {
				bound = ecs::Entity{reader.ReadUInt64()};
				if (!reader.ReadRaw(code.data(), code.size()) || bound == ecs::NULL_ENTITY) return false;
			} else if (kind == PoseKind::Full) {
				if (!reader.ReadRaw(code.data(), code.size())) return false;
			} else {
				// Read the whole body before deciding, so a missed entry leaves
				// the stream in step.
				const uint64_t age = header >> AGE_SHIFT;
				std::array<int32_t, AXES> step{};
				uint32_t rotation = 0;
				const bool rotated = (header & ROTATION_BIT) != 0;
				if (kind == PoseKind::Delta) {
					for (size_t axis = 0; axis < AXES; axis++)
						step[axis] = (header & WIDE_BIT) != 0 ? reader.ReadInt16() : reader.ReadInt8();
					if (rotated) rotation = reader.ReadUInt32();
				}
				if (reader.Failed()) return false;

				if (index < Slots.size() && Slots[index].Entity != ecs::NULL_ENTITY && age <= revision) {
					const Slot &slot = Slots[index];
					for (size_t kept = 0; kept < KEPT; kept++)
						if (slot.Revisions[kept] == revision - age && slot.Revisions[kept] != 0)
							baseline = &slot.Codes[kept];
				}
				if (baseline == nullptr) {
					missed++;
					continue;
				}
				code = *baseline;
				if (kind == PoseKind::Delta) {
					for (size_t axis = 0; axis < AXES; axis++) {
						const int32_t value = Axis(code, axis) + step[axis];
						if (value < INT16_MIN || value > INT16_MAX) return false;
						SetAxis(code, axis, value);
					}
					if (rotated) {
						core::ByteWriter written;
						written.WriteUInt32(rotation);
						std::memcpy(code.data() + ROTATION_AT, written.Bytes().data(), sizeof(uint32_t));
					}
				}
			}

			if (!HasPoseCode(code)) return false;

			if (kind == PoseKind::Bind) {
				// The sender hands out the lowest free slot, so a table grows a
				// little at a time; a binding far past the end is refused.
				if (index >= Slots.size() + MAXIMUM_POSE_GROWTH) return false;
				if (index >= Slots.size()) Slots.resize(index + 1);
				Slot &slot = Slots[index];
				if (slot.Entity != bound) {
					// A late binding older than the slot's current one is stale.
					if (slot.Entity != ecs::NULL_ENTITY && revision < slot.BoundRevision) {
						missed++;
						continue;
					}
					slot = Slot{};
					slot.Entity = bound;
					slot.BoundRevision = revision;
				}
				// A repeated binding to the same entity keeps the codes it holds,
				// because later entries may name them as baselines.
				slot.BoundRevision = std::min(slot.BoundRevision, revision);
			}

			if (index >= Slots.size() || Slots[index].Entity == ecs::NULL_ENTITY ||
				revision < Slots[index].BoundRevision) {
				missed++;
				continue;
			}

			Slot &slot = Slots[index];
			slot.Revisions[slot.Next] = revision;
			slot.Codes[slot.Next] = code;
			slot.Next = static_cast<uint8_t>((slot.Next + 1) % KEPT);
			entities.push_back(slot.Entity);
			codes.insert(codes.end(), code.begin(), code.end());
		}
		return reader.Remaining() == 0;
	}
}

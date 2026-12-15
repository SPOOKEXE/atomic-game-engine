#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/LimbPose.hpp>
#include <engine/game/Play.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Ragdoll.hpp>

#include <algorithm>
#include <cmath>

namespace engine::game {

	namespace {
		// One quaternion component of a unit quaternion, and back.
		int16_t Quantise(float value) {
			return static_cast<int16_t>(std::lround(std::clamp(value, -1.0f, 1.0f) * 32767.0f));
		}
		float Restore(int16_t value) {
			return static_cast<float>(value) / 32767.0f;
		}
	}

	std::vector<physics::LimbPose> ReadLimbPose(const ecs::Store &store, ecs::Entity player) {
		std::vector<physics::LimbPose> pose;
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
		if (rig == nullptr) return pose;
		const ecs::Entity controller = scene::RagdollControllerOf(store, rig->Humanoid);
		const auto *row = store.Get<scene::RagdollController>(controller);
		if (row == nullptr || !row->Enabled || row->Limp) return pose;
		for (const scene::RagdollLimbUse &limb : scene::RagdollLimbs(store, controller))
			pose.push_back({limb.Bone, scene::PosedInRig(store, limb.Bone)});
		return pose;
	}

	std::vector<std::byte> EncodeLimbPose(std::span<const physics::LimbPose> pose) {
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::LimbPose));
		writer.WriteUInt8(static_cast<uint8_t>(std::min(pose.size(), scene::MAXIMUM_RAGDOLL_LIMBS)));
		for (const physics::LimbPose &limb :
			 pose.first(std::min(pose.size(), scene::MAXIMUM_RAGDOLL_LIMBS))) {
			writer.WriteUInt64(limb.Bone.Id);
			writer.WriteFloat(limb.InRig.Position.X);
			writer.WriteFloat(limb.InRig.Position.Y);
			writer.WriteFloat(limb.InRig.Position.Z);
			const glm::quat turn = glm::normalize(limb.InRig.Rotation());
			for (const float part : {turn.x, turn.y, turn.z, turn.w})
				writer.WriteInt16(Quantise(part));
		}
		const std::span<const std::byte> bytes = writer.Bytes();
		return {bytes.begin(), bytes.end()};
	}

	bool DecodeLimbPose(std::span<const std::byte> bytes, std::vector<physics::LimbPose> &out) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::LimbPose)) return false;
		const size_t count = reader.ReadUInt8();
		if (reader.Failed() || count == 0 || count > scene::MAXIMUM_RAGDOLL_LIMBS) return false;
		std::vector<physics::LimbPose> pose(count);
		for (physics::LimbPose &limb : pose) {
			limb.Bone.Id = reader.ReadUInt64();
			const float x = reader.ReadFloat(), y = reader.ReadFloat(), z = reader.ReadFloat();
			float turn[4];
			for (float &part : turn)
				part = Restore(reader.ReadInt16());
			const float length =
				std::sqrt(turn[0] * turn[0] + turn[1] * turn[1] + turn[2] * turn[2] + turn[3] * turn[3]);
			if (!(length > 0.5f)) return false;
			limb.InRig = core::CFrame(
				{x, y, z}, glm::quat(turn[3] / length, turn[0] / length, turn[1] / length, turn[2] / length)
			);
		}
		if (reader.Failed() || !reader.AtEnd()) return false;
		out = std::move(pose);
		return true;
	}
}

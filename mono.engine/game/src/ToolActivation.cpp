#include <engine/core/Bytes.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/ToolActivation.hpp>

namespace engine::game {

	std::vector<std::byte> EncodeToolActivation(const scene::ToolActivationRequest &request) {
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::ToolActivation));
		writer.WriteUInt64(request.Tool.Id);
		writer.WriteBool(request.Active);
		const std::span<const std::byte> bytes = writer.Bytes();
		return {bytes.begin(), bytes.end()};
	}

	bool DecodeToolActivation(std::span<const std::byte> bytes, scene::ToolActivationRequest &out) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::ToolActivation)) return false;
		scene::ToolActivationRequest request;
		request.Tool.Id = reader.ReadUInt64();
		request.Active = reader.ReadBool();
		if (reader.Failed() || !reader.AtEnd() || request.Tool == ecs::NULL_ENTITY) return false;
		out = request;
		return true;
	}
}

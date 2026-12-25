#include <engine/ecs/Schema.hpp>
#include <engine/replication/Protocol.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <limits>
#include <type_traits>
#include <utility>

namespace engine::replication {

	namespace {
		constexpr bool PACKED_ENTITY_IDS =
			std::endian::native == std::endian::little && std::is_trivially_copyable_v<ecs::Entity> &&
			std::is_standard_layout_v<ecs::Entity> && sizeof(ecs::Entity) == sizeof(uint64_t) &&
			offsetof(ecs::Entity, Id) == 0;

		void WriteFront(core::ByteWriter &writer, MessageKind kind) {
			writer.WriteUInt16(PROTOCOL_VERSION);
			writer.WriteUInt8(static_cast<uint8_t>(kind));
		}

		void WriteBytes(core::ByteWriter &writer, std::span<const std::byte> bytes) {
			writer.WriteUInt32(static_cast<uint32_t>(bytes.size()));
			writer.WriteRaw(bytes.data(), bytes.size());
		}

		bool ReadBytes(core::ByteReader &reader, std::vector<std::byte> &into) {
			const uint32_t count = reader.ReadUInt32();
			if (reader.Failed() || count > reader.Remaining()) {
				return false;
			}

			into.resize(count);
			if (count > 0) {
				reader.ReadRaw(into.data(), into.size());
			}
			return !reader.Failed();
		}

		void WriteEntities(core::ByteWriter &writer, const std::vector<ecs::Entity> &entities) {
			writer.WriteUInt32(static_cast<uint32_t>(entities.size()));
			// The wire is little endian. Copy handles only when their object layout agrees.
			if constexpr (PACKED_ENTITY_IDS) {
				writer.WriteRaw(entities.data(), entities.size() * sizeof(uint64_t));
			} else {
				for (const ecs::Entity entity : entities) {
					writer.WriteUInt64(entity.Id);
				}
			}
		}

		bool ReadEntities(core::ByteReader &reader, std::vector<ecs::Entity> &into) {
			const uint32_t count = reader.ReadUInt32();
			if (reader.Failed() || count > MAXIMUM_ENTRIES) {
				return false;
			}

			if (static_cast<size_t>(count) * sizeof(uint64_t) > reader.Remaining()) {
				return false;
			}

			into.resize(count);
			if constexpr (PACKED_ENTITY_IDS) {
				return reader.ReadRaw(into.data(), static_cast<size_t>(count) * sizeof(uint64_t));
			} else {
				for (uint32_t index = 0; index < count; index++) {
					into[index] = ecs::Entity{reader.ReadUInt64()};
				}
			}
			return !reader.Failed();
		}

		// The least a name takes: its length and one letter.
		constexpr size_t MINIMUM_NAME_BYTES = 4 + 1;

		void WriteOrigin(core::ByteWriter &writer, const MessageOrigin &origin) {
			const bool away = origin.Steps != std::array<int64_t, 3>{};
			writer.WriteBool(away);
			if (!away) return;
			for (const int64_t axis : origin.Steps)
				writer.WriteInt64(axis);
			writer.WriteFloat(origin.Step);
		}

		bool ReadOrigin(core::ByteReader &reader, MessageOrigin &into) {
			if (!reader.ReadBool()) return !reader.Failed();
			for (int64_t &axis : into.Steps)
				axis = reader.ReadInt64();
			into.Step = reader.ReadFloat();
			world::WorldOrigin origin;
			origin.Steps = into.Steps;
			origin.Step = into.Step;
			return !reader.Failed() && world::IsValid(origin);
		}
	}

	MessageOrigin OriginOf(const ecs::Store &store) {
		const world::WorldOrigin origin = world::WorldOriginOf(store);
		return {origin.Steps, origin.Step};
	}

	const char *Describe(MessageKind kind) {
		switch (kind) {
		case MessageKind::SnapshotChunk:
			return "snapshot chunk";
		case MessageKind::Delta:
			return "delta";
		case MessageKind::Structure:
			return "structure";
		case MessageKind::Input:
			return "input";
		case MessageKind::Applied:
			return "applied";
		case MessageKind::Identify:
			return "identify";
		case MessageKind::User:
			return "user";
		case MessageKind::GroupSignatures:
			return "group signatures";
		case MessageKind::Disputed:
			return "disputed";
		case MessageKind::Schemas:
			return "schemas";
		case MessageKind::InputsAgain:
			return "inputs again";
		}
		return "?";
	}

	void WriteMessage(core::ByteWriter &writer, const Identify &identify) {
		WriteFront(writer, MessageKind::Identify);
		writer.WriteRaw(identify.Key.Value.data(), identify.Key.Value.size());
		writer.WriteRaw(identify.Signature.Value.data(), identify.Signature.Value.size());
	}

	void WriteMessage(core::ByteWriter &writer, const SchemaChunk &chunk) {
		WriteFront(writer, MessageKind::Schemas);
		writer.WriteName(chunk.Component);
		writer.WriteUInt32(chunk.TotalBytes);
		writer.WriteUInt32(chunk.Offset);
		WriteBytes(writer, chunk.Bytes);
	}

	void WriteMessage(core::ByteWriter &writer, const SnapshotChunk &chunk) {
		WriteFront(writer, MessageKind::SnapshotChunk);
		writer.WriteUInt8(static_cast<uint8_t>(chunk.Stage));
		writer.WriteUInt64(chunk.Tick);
		writer.WriteUInt64(chunk.Revision);
		writer.WriteUInt32(chunk.TotalBytes);
		writer.WriteUInt32(chunk.Offset);
		writer.WriteUInt32(chunk.Structures);
		WriteOrigin(writer, chunk.Origin);
		WriteBytes(writer, chunk.Bytes);
	}

	void MarkFinal(std::span<std::byte> message, uint64_t settled) {
		// The front, four ticks and revisions, and the part number.
		constexpr size_t FINAL_AT =
			sizeof(uint16_t) + sizeof(uint8_t) + 4 * sizeof(uint64_t) + sizeof(uint16_t);
		constexpr size_t FINAL_BYTES = sizeof(uint8_t) + sizeof(uint64_t);
		if (PeekMessageKind(message) != MessageKind::Delta || message.size() < FINAL_AT + FINAL_BYTES) return;
		core::ByteWriter fields;
		fields.WriteBool(true);
		fields.WriteUInt64(settled);
		std::ranges::copy(fields.Bytes(), message.begin() + FINAL_AT);
	}

	void WriteMessage(core::ByteWriter &writer, const Delta &delta) {
		WriteFront(writer, MessageKind::Delta);
		writer.WriteUInt64(delta.Tick);
		writer.WriteUInt64(delta.Revision);
		writer.WriteUInt64(delta.Baseline);
		writer.WriteUInt64(delta.BaselineRevision);

		writer.WriteUInt16(delta.Part);
		writer.WriteBool(delta.Final);
		writer.WriteUInt64(delta.Settled);
		writer.WriteUInt32(delta.Structures);
		writer.WriteUInt64(delta.ConsumedInput);
		WriteOrigin(writer, delta.Origin);

		writer.WriteUInt32(static_cast<uint32_t>(delta.Components.size()));
		for (const ComponentDelta &component : delta.Components) {
			writer.WriteName(component.Component);
			WriteEntities(writer, component.Entities);
			WriteBytes(writer, component.Values);
			WriteEntities(writer, component.Removed);
			writer.WriteUInt32(component.PoseCount);
			WriteBytes(writer, component.Poses);
		}
	}

	void WriteMessage(core::ByteWriter &writer, const Structure &structure) {
		WriteFront(writer, MessageKind::Structure);
		writer.WriteUInt64(structure.Tick);
		writer.WriteUInt64(structure.Revision);
		WriteEntities(writer, structure.Created);
		WriteEntities(writer, structure.Destroyed);
		WriteEntities(writer, structure.Forgotten);
		WriteBytes(writer, structure.Owed);
	}

	void WriteMessage(core::ByteWriter &writer, const Input &input) {
		WriteFront(writer, MessageKind::Input);
		writer.WriteUInt64(input.Tick);
		writer.WriteUInt64(input.Sequence);
		WriteBytes(writer, input.Bytes);
	}

	void WriteMessage(core::ByteWriter &writer, const InputsAgain &again) {
		WriteFront(writer, MessageKind::InputsAgain);
		writer.WriteUInt64(again.First);
		writer.WriteUInt8(static_cast<uint8_t>(again.Inputs.size()));
		writer.WriteUInt64(again.Inputs.empty() ? 0 : again.Inputs.front().Tick);
		// A held key makes the same input every tick, so each is written as the
		// bytes in the middle that the one before it does not have.
		std::span<const std::byte> before;
		uint64_t tick = again.Inputs.empty() ? 0 : again.Inputs.front().Tick;
		for (const Input &input : again.Inputs) {
			const std::span<const std::byte> bytes = input.Bytes;
			const size_t shared = std::min(before.size(), bytes.size());
			size_t front = 0;
			while (front < shared && before[front] == bytes[front])
				front++;
			size_t back = 0;
			while (back < shared - front &&
				   before[before.size() - 1 - back] == bytes[bytes.size() - 1 - back])
				back++;
			writer.WriteUInt16(static_cast<uint16_t>(input.Tick - tick));
			writer.WriteUInt8(static_cast<uint8_t>(bytes.size()));
			writer.WriteUInt8(static_cast<uint8_t>(front));
			writer.WriteUInt8(static_cast<uint8_t>(back));
			writer.WriteRaw(bytes.data() + front, bytes.size() - front - back);
			before = bytes;
			tick = input.Tick;
		}
	}

	std::optional<MessageKind> PeekMessageKind(std::span<const std::byte> message) {
		core::ByteReader reader(message);
		const uint16_t version = reader.ReadUInt16();
		const uint8_t kind = reader.ReadUInt8();
		if (reader.Failed() || version != PROTOCOL_VERSION || kind >= MESSAGE_KINDS) {
			return std::nullopt;
		}
		return static_cast<MessageKind>(kind);
	}

	void TrafficBreakdown::Count(std::span<const std::byte> message) {
		if (const auto kind = PeekMessageKind(message)) {
			const auto index = static_cast<size_t>(*kind);
			++Messages[index];
			Bytes[index] += message.size();
		} else {
			++UnknownMessages;
			UnknownBytes += message.size();
		}
	}

	uint64_t TrafficBreakdown::TotalBytes() const {
		uint64_t total = UnknownBytes;
		for (const uint64_t bytes : Bytes)
			total += bytes;
		return total;
	}

	void WriteMessage(core::ByteWriter &writer, const User &user) {
		WriteFront(writer, MessageKind::User);
		writer.WriteUInt64(user.After);
		WriteBytes(writer, user.Bytes);
	}

	void WriteMessage(core::ByteWriter &writer, const GroupSignatures &signatures) {
		WriteFront(writer, MessageKind::GroupSignatures);
		writer.WriteUInt64(signatures.Tick);

		writer.WriteUInt32(static_cast<uint32_t>(signatures.Components.size()));
		for (const core::Name component : signatures.Components) {
			writer.WriteName(component);
		}

		writer.WriteUInt32(static_cast<uint32_t>(signatures.Groups.size()));
		for (const AuditGroup &group : signatures.Groups) {
			writer.WriteUInt32(group.Group);
			WriteEntities(writer, group.Entities);
			writer.WriteRaw(group.Digest.Digest.data(), group.Digest.Digest.size());
		}
	}

	void WriteMessage(core::ByteWriter &writer, const Disputed &disputed) {
		WriteFront(writer, MessageKind::Disputed);
		writer.WriteUInt64(disputed.Tick);
		writer.WriteUInt32(static_cast<uint32_t>(disputed.Groups.size()));
		for (const uint32_t group : disputed.Groups) {
			writer.WriteUInt32(group);
		}
	}

	void WriteMessage(core::ByteWriter &writer, const Applied &applied) {
		WriteFront(writer, MessageKind::Applied);
		writer.WriteUInt64(applied.Tick);
		writer.WriteUInt64(applied.Revision);
		writer.WriteUInt64(applied.ConsumedInput);
		writer.WriteUInt8(applied.Lanes);
		writer.WriteUInt64(applied.Settled);
	}

	bool ReadMessage(core::ByteReader &reader, Message &message, MessageNames names) {
		// An invalid name is one this message may not bring.
		const auto nameOf = [names](std::string_view text) {
			return names == MessageNames::Any || core::Name::Exists(text) ? core::Name(text) : core::Name{};
		};

		if (reader.ReadUInt16() != PROTOCOL_VERSION) {
			return false;
		}

		const uint8_t kind = reader.ReadUInt8();
		if (reader.Failed() || kind >= MESSAGE_KINDS) {
			return false;
		}

		Message read;
		read.Kind = static_cast<MessageKind>(kind);

		switch (read.Kind) {
		case MessageKind::Schemas: {
			const std::string_view name = reader.ReadString();
			read.Schema.TotalBytes = reader.ReadUInt32();
			read.Schema.Offset = reader.ReadUInt32();
			const uint32_t count = reader.ReadUInt32();
			if (reader.Failed() || name.empty() ||
				name.size() > ecs::Schemas::MAXIMUM_DEFINITION_NAME_BYTES ||
				read.Schema.TotalBytes < sizeof(uint32_t) ||
				read.Schema.TotalBytes > ecs::Schemas::MAXIMUM_DEFINITION_BYTES || count == 0 ||
				count > reader.Remaining() ||
				static_cast<uint64_t>(read.Schema.Offset) + count > read.Schema.TotalBytes)
				return false;
			read.Schema.Bytes.resize(count);
			reader.ReadRaw(read.Schema.Bytes.data(), count);
			read.Schema.Component = nameOf(name);
			if (!read.Schema.Component.IsValid()) return false;
			break;
		}

		case MessageKind::SnapshotChunk: {
			// Range-checked here rather than cast blindly, for the reason this
			// module's `AGENTS.md` gives about `MessageKind`: a value outside
			// the enum reaches a `-Wswitch`-checked switch that has no arm for
			// it, and the compiler cannot warn about a number it never saw.
			const uint8_t stage = reader.ReadUInt8();
			if (reader.Failed() || stage > static_cast<uint8_t>(SnapshotStage::Overlay)) {
				return false;
			}
			read.Chunk.Stage = static_cast<SnapshotStage>(stage);

			read.Chunk.Tick = reader.ReadUInt64();
			read.Chunk.Revision = reader.ReadUInt64();
			read.Chunk.TotalBytes = reader.ReadUInt32();
			read.Chunk.Offset = reader.ReadUInt32();
			read.Chunk.Structures = reader.ReadUInt32();
			if (!ReadOrigin(reader, read.Chunk.Origin) || !ReadBytes(reader, read.Chunk.Bytes)) {
				return false;
			}

			const uint64_t end = static_cast<uint64_t>(read.Chunk.Offset) + read.Chunk.Bytes.size();
			// The receiver allocates the total from the first chunk it sees, so a
			// total no unpacked snapshot could come from is refused here.
			if (end > read.Chunk.TotalBytes || read.Chunk.TotalBytes > MAXIMUM_SNAPSHOT_BYTES) {
				return false;
			}
			break;
		}

		case MessageKind::Delta: {
			read.Delta.Tick = reader.ReadUInt64();
			read.Delta.Revision = reader.ReadUInt64();
			read.Delta.Baseline = reader.ReadUInt64();
			read.Delta.BaselineRevision = reader.ReadUInt64();
			read.Delta.Part = reader.ReadUInt16();
			read.Delta.Final = reader.ReadBool();
			read.Delta.Settled = reader.ReadUInt64();
			read.Delta.Structures = reader.ReadUInt32();
			read.Delta.ConsumedInput = reader.ReadUInt64();

			if (!ReadOrigin(reader, read.Delta.Origin) || read.Delta.Part >= MAXIMUM_PARTS) {
				return false;
			}

			// A name of one letter, and a count for each of the other five fields.
			constexpr size_t LEAST_COMPONENT_BYTES = 6 * sizeof(uint32_t) + 1;
			const uint32_t components = reader.ReadUInt32();
			if (reader.Failed() || components > MAXIMUM_ENTRIES ||
				components > reader.Remaining() / LEAST_COMPONENT_BYTES) {
				return false;
			}

			read.Delta.Components.reserve(components);
			for (uint32_t index = 0; index < components; index++) {
				ComponentDelta component;
				component.Component = nameOf(reader.ReadString());
				if (reader.Failed() || !component.Component.IsValid()) {
					return false;
				}
				if (!ReadEntities(reader, component.Entities) || !ReadBytes(reader, component.Values) ||
					!ReadEntities(reader, component.Removed)) {
					return false;
				}
				// Every entry is at least a slot byte and a header byte.
				component.PoseCount = reader.ReadUInt32();
				if (reader.Failed() || component.PoseCount > MAXIMUM_ENTRIES ||
					!ReadBytes(reader, component.Poses) ||
					component.Poses.size() < static_cast<size_t>(component.PoseCount) * 2) {
					return false;
				}
				read.Delta.Components.push_back(std::move(component));
			}
			break;
		}

		case MessageKind::Structure:
			read.Structure.Tick = reader.ReadUInt64();
			read.Structure.Revision = reader.ReadUInt64();
			if (reader.Failed() || !ReadEntities(reader, read.Structure.Created) ||
				!ReadEntities(reader, read.Structure.Destroyed) ||
				!ReadEntities(reader, read.Structure.Forgotten) || !ReadBytes(reader, read.Structure.Owed) ||
				(!read.Structure.Owed.empty() &&
				 read.Structure.Owed.size() != read.Structure.Created.size())) {
				return false;
			}
			break;

		case MessageKind::Input:
			read.Input.Tick = reader.ReadUInt64();
			read.Input.Sequence = reader.ReadUInt64();
			if (reader.Failed() || !ReadBytes(reader, read.Input.Bytes)) {
				return false;
			}
			break;

		case MessageKind::InputsAgain: {
			InputsAgain &again = read.InputsAgain;
			again.First = reader.ReadUInt64();
			const uint8_t count = reader.ReadUInt8();
			uint64_t tick = reader.ReadUInt64();
			if (reader.Failed() || count < 2 || count > MAXIMUM_REPEATED_INPUTS || again.First == 0 ||
				again.First > std::numeric_limits<uint64_t>::max() - count) {
				return false;
			}
			again.Inputs.resize(count);
			std::span<const std::byte> before;
			for (size_t index = 0; index < count; index++) {
				Input &input = again.Inputs[index];
				const uint16_t later = reader.ReadUInt16();
				const size_t size = reader.ReadUInt8();
				const size_t front = reader.ReadUInt8();
				const size_t back = reader.ReadUInt8();
				if (reader.Failed() || size > MAXIMUM_REPEATED_INPUT_BYTES || front > before.size() ||
					back > before.size() - front || front + back > size ||
					later > std::numeric_limits<uint64_t>::max() - tick || (index == 0 && later != 0)) {
					return false;
				}
				tick += later;
				input.Tick = tick;
				input.Sequence = again.First + index;
				input.Bytes.resize(size);
				std::ranges::copy(before.first(front), input.Bytes.begin());
				std::ranges::copy(before.last(back), input.Bytes.end() - static_cast<ptrdiff_t>(back));
				const size_t middle = size - front - back;
				if (middle > 0 && !reader.ReadRaw(input.Bytes.data() + front, middle)) return false;
				before = input.Bytes;
			}
			break;
		}

		case MessageKind::Applied:
			read.Applied.Tick = reader.ReadUInt64();
			read.Applied.Revision = reader.ReadUInt64();
			read.Applied.ConsumedInput = reader.ReadUInt64();
			read.Applied.Lanes = reader.ReadUInt8();
			read.Applied.Settled = reader.ReadUInt64();
			if (reader.Failed()) return false;
			break;

		case MessageKind::Identify:
			if (!reader.ReadRaw(read.Identify.Key.Value.data(), read.Identify.Key.Value.size()) ||
				!reader.ReadRaw(read.Identify.Signature.Value.data(), read.Identify.Signature.Value.size())) {
				return false;
			}
			break;

		case MessageKind::User:
			read.User.After = reader.ReadUInt64();
			if (!ReadBytes(reader, read.User.Bytes)) {
				return false;
			}
			break;

		case MessageKind::GroupSignatures: {
			read.Signatures.Tick = reader.ReadUInt64();

			const uint32_t components = reader.ReadUInt32();
			if (reader.Failed() || components > reader.Remaining() / MINIMUM_NAME_BYTES) {
				return false;
			}

			read.Signatures.Components.reserve(components);
			for (uint32_t index = 0; index < components; index++) {
				const core::Name component = nameOf(reader.ReadString());
				if (reader.Failed() || !component.IsValid()) {
					return false;
				}
				read.Signatures.Components.push_back(component);
			}

			const uint32_t groups = reader.ReadUInt32();
			if (reader.Failed() || groups > MAXIMUM_AUDIT_GROUPS) {
				return false;
			}

			read.Signatures.Groups.reserve(groups);
			for (uint32_t index = 0; index < groups; index++) {
				AuditGroup group;
				group.Group = reader.ReadUInt32();
				if (reader.Failed() || !ReadEntities(reader, group.Entities)) {
					return false;
				}
				if (!reader.ReadRaw(group.Digest.Digest.data(), group.Digest.Digest.size())) {
					return false;
				}
				read.Signatures.Groups.push_back(std::move(group));
			}
			break;
		}

		case MessageKind::Disputed: {
			read.Disputed.Tick = reader.ReadUInt64();

			const uint32_t groups = reader.ReadUInt32();
			if (reader.Failed() || groups > MAXIMUM_AUDIT_GROUPS) {
				return false;
			}

			read.Disputed.Groups.resize(groups);
			for (uint32_t index = 0; index < groups; index++) {
				read.Disputed.Groups[index] = reader.ReadUInt32();
			}
			if (reader.Failed()) {
				return false;
			}
			break;
		}
		}

		// A replication packet carries exactly one message. Leaving a suffix for a
		// hypothetical second parser would give the same bytes two meanings.
		if (reader.Failed() || !reader.AtEnd()) {
			return false;
		}

		message = std::move(read);
		return true;
	}
}

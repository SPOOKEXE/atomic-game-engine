#include "V5WelcomeRetry.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Values.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <studio/EditStream.hpp>
#include <utility>

namespace studio {

	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;
	using engine::world::WorldId;

	namespace {
		constexpr std::string_view SERVER_IDENTITY_DOMAIN = "atomic.studio.server.v1";
		constexpr std::string_view CLIENT_IDENTITY_DOMAIN = "atomic.studio.client.v1";

		std::span<const std::byte> BytesOf(std::string_view text) {
			return {reinterpret_cast<const std::byte *>(text.data()), text.size()};
		}

		std::optional<engine::assets::SigningKey>
		DeriveIdentity(const network::SessionKey &key, std::string_view domain) {
			const std::array<std::byte, network::SessionKey::TAG_BYTES> seed = key.Tag(BytesOf(domain));
			return engine::assets::SigningKey::FromSeed(seed);
		}

		// How this session is paced.
		//
		// **A short keep-alive, and it is load-bearing rather than tidy.** An
		// acknowledgement rides on an outgoing packet, and an edit stream sends
		// nothing between edits - no world, no delta, no input. At the default
		// one-second keep-alive the reliable window therefore goes
		// unacknowledged for up to a second, and a burst of edits inside that
		// second is refused by a link that is working perfectly.
		//
		// A tenth of a second costs ten small datagrams a second per editor,
		// which against a session carrying whole subtrees is nothing, and it
		// bounds how long an edit can wait to be acknowledged rather than
		// leaving it to whenever the next one happens to be sent.
		engine::replication::SessionSettings EditSession() {
			engine::replication::SessionSettings settings;
			settings.Link.KeepAliveSeconds = 0.1;
			return settings;
		}

		// The frame's magic, so a payload that is not a waypoint fails at its
		// first four bytes rather than somewhere inside a path.
		constexpr uint32_t EDIT_MAGIC = 0x45445441; // "ATDE"

		// The frame version. Refused when unknown, for the reason every other
		// format here gives: a reader that guesses mis-parses hostile bytes.
		constexpr uint16_t EDIT_VERSION = 4;
		constexpr uint16_t LEGACY_EDIT_VERSION = 3;
		constexpr uint16_t HANDSHAKE_VERSION = 5;
		// Version 4 plus incoming references on single-node rebuilds.
		constexpr uint16_t INCOMING_EDIT_VERSION = 6;
		// Version 6 plus the document item of each reference, for subtrees.
		constexpr uint16_t SUBTREE_EDIT_VERSION = 7;

		// The most parts outside a subtree one rebuild points back at its
		// Materials on a peer. Each costs a path and a lookup at both ends.
		constexpr size_t MAXIMUM_MATERIAL_USERS = 1024;

		// Whether a record is a subtree with references beside its document.
		bool SubtreeReferences(const EditRecord &record) {
			return !record.SingleNodeDocument &&
				   (!record.DocumentReferences.empty() || !record.IncomingReferences.empty());
		}

		// The most records one waypoint may carry.
		//
		// A recording that touched more than this is a recording nobody made by
		// hand, and the bound is what stops a peer allocating from a length
		// field somebody else wrote.
		constexpr uint32_t MAXIMUM_RECORDS = 4096;

		// The most names one path may have, matching `InstancePath.cpp`'s own
		// cap. A tree this deep is a tree nobody authored.
		constexpr uint32_t MAXIMUM_DEPTH = 64;

		void WritePath(engine::core::ByteWriter &writer, const InstancePath &path) {
			writer.WriteUInt32(static_cast<uint32_t>(path.size()));
			for (const std::string &name : path) {
				writer.WriteString(name);
			}
		}

		bool ReadPath(engine::core::ByteReader &reader, InstancePath &path) {
			const uint32_t depth = reader.ReadUInt32();
			if (reader.Failed() || depth > MAXIMUM_DEPTH) {
				return false;
			}
			path.clear();
			path.reserve(depth);
			for (uint32_t index = 0; index < depth; ++index) {
				path.emplace_back(reader.ReadString());
				if (reader.Failed()) {
					return false;
				}
			}
			return true;
		}

		// The most locks one table or one snapshot may carry, matching
		// `LockSettings::MaximumHolds`. Checked before anything is reserved: a
		// length field is what somebody writes to make a peer allocate.
		constexpr uint32_t MAXIMUM_LOCKS = 256;

		// The most views one presence batch may carry. Far above any session
		// size the editor limit allows, and checked before anything is reserved.
		constexpr uint32_t MAXIMUM_PRESENCE_BATCH = 256;

		void WritePresence(
			engine::core::ByteWriter &writer,
			EditorId editor,
			std::string_view name,
			std::string_view world,
			const engine::core::Vector3 &position,
			const InstancePath &selection
		) {
			writer.WriteUInt32(editor);
			writer.WriteString(name);
			writer.WriteString(world);
			writer.WriteFloat(position.X);
			writer.WriteFloat(position.Y);
			writer.WriteFloat(position.Z);
			WritePath(writer, selection);
		}

		bool ReadPresence(engine::core::ByteReader &reader, RemotePresence &presence) {
			presence.Editor = reader.ReadUInt32();
			presence.DisplayName = reader.ReadString();
			presence.World = reader.ReadString();
			presence.Position.X = reader.ReadFloat();
			presence.Position.Y = reader.ReadFloat();
			presence.Position.Z = reader.ReadFloat();
			if (!ReadPath(reader, presence.Selection)) return false;
			return !reader.Failed() && presence.DisplayName.size() <= MAXIMUM_DISPLAY_NAME_BYTES * 2 &&
				   presence.World.size() <= 256 && std::isfinite(presence.Position.X) &&
				   std::isfinite(presence.Position.Y) && std::isfinite(presence.Position.Z);
		}

		bool SameView(const RemotePresence &left, const RemotePresence &right) {
			return left.DisplayName == right.DisplayName && left.World == right.World &&
				   left.Position == right.Position && left.Selection == right.Selection;
		}

		void WriteRecords(
			engine::core::ByteWriter &writer, std::span<const EditRecord> records, uint16_t version
		) {
			writer.WriteUInt32(static_cast<uint32_t>(records.size()));
			for (const EditRecord &record : records) {
				writer.WriteUInt8(static_cast<uint8_t>(record.Kind));
				writer.WriteString(record.World);
				WritePath(writer, record.Subject);
				WritePath(writer, record.OldParent);
				WritePath(writer, record.NewParent);
				writer.WriteString(record.Document);
				writer.WriteString(record.Property);
				writer.WriteUInt8(record.PropertyType);
				writer.WriteString(record.Before);
				writer.WriteString(record.After);
				writer.WriteString(record.Description);
				writer.WriteUInt32(static_cast<uint32_t>(record.UiDocument.size()));
				writer.WriteRaw(record.UiDocument.data(), record.UiDocument.size());
				writer.WriteUInt32(static_cast<uint32_t>(record.UiImportParents.size()));
				for (const InstancePath &parent : record.UiImportParents)
					WritePath(writer, parent);
				if (version >= 4) {
					writer.WriteUInt8(record.SingleNodeDocument ? 1 : 0);
					writer.WriteUInt32(static_cast<uint32_t>(record.DocumentReferences.size()));
					for (const auto &reference : record.DocumentReferences) {
						writer.WriteString(reference.Property);
						WritePath(writer, reference.Target);
						if (version == SUBTREE_EDIT_VERSION) {
							writer.WriteUInt32(reference.Item);
							writer.WriteString(reference.Component);
						}
					}
					WritePath(writer, record.BeforeReference);
					WritePath(writer, record.AfterReference);
				}
				if (version >= INCOMING_EDIT_VERSION) {
					writer.WriteUInt32(static_cast<uint32_t>(record.IncomingReferences.size()));
					for (const auto &reference : record.IncomingReferences) {
						writer.WriteString(reference.Property);
						WritePath(writer, reference.Owner);
						if (version == SUBTREE_EDIT_VERSION) writer.WriteUInt32(reference.Item);
					}
				}
			}
		}

		bool
		ReadRecords(engine::core::ByteReader &reader, std::vector<EditRecord> &records, uint16_t version) {
			const uint32_t count = reader.ReadUInt32();
			if (reader.Failed() || count > MAXIMUM_RECORDS) {
				return false;
			}

			records.clear();
			records.reserve(count);
			for (uint32_t index = 0; index < count; ++index) {
				EditRecord record;

				const uint8_t kind = reader.ReadUInt8();
				if (reader.Failed() || kind > static_cast<uint8_t>(CommandKind::UiDocumentImport)) {
					return false;
				}
				record.Kind = static_cast<CommandKind>(kind);

				record.World = reader.ReadString();
				if (!ReadPath(reader, record.Subject) || !ReadPath(reader, record.OldParent) ||
					!ReadPath(reader, record.NewParent)) {
					return false;
				}
				record.Document = reader.ReadString();
				record.Property = reader.ReadString();
				record.PropertyType = reader.ReadUInt8();
				if (version < 4 && record.Kind == CommandKind::Property &&
					record.PropertyType == static_cast<uint8_t>(engine::ecs::PropertyType::Reference))
					return false;
				record.Before = reader.ReadString();
				record.After = reader.ReadString();
				record.Description = reader.ReadString();
				const uint32_t documentBytes = reader.ReadUInt32();
				if (reader.Failed() || documentBytes > engine::gui::DocumentLimits::HARD_MAXIMUM_BINARY_BYTES)
					return false;
				const std::span<const std::byte> document = reader.ReadRawView(documentBytes);
				if (reader.Failed()) return false;
				record.UiDocument.assign(document.begin(), document.end());
				const uint32_t parents = reader.ReadUInt32();
				if (reader.Failed() || parents > engine::gui::DocumentLimits::HARD_MAXIMUM_NODES)
					return false;
				record.UiImportParents.resize(parents);
				for (InstancePath &parent : record.UiImportParents)
					if (!ReadPath(reader, parent)) return false;
				if (version >= 4) {
					const uint8_t singleNode = reader.ReadUInt8();
					const uint32_t references = reader.ReadUInt32();
					if (reader.Failed() || singleNode > 1 || references > MAXIMUM_RECORDS) return false;
					record.SingleNodeDocument = singleNode != 0;
					record.DocumentReferences.reserve(references);
					for (uint32_t referenceIndex = 0; referenceIndex < references; ++referenceIndex) {
						EditRecord::DocumentReference reference;
						reference.Property = reader.ReadString();
						if (reader.Failed() || reference.Property.empty() ||
							!ReadPath(reader, reference.Target) || reference.Target.empty())
							return false;
						if (version == SUBTREE_EDIT_VERSION) {
							reference.Item = reader.ReadUInt32();
							reference.Component = reader.ReadString();
							if (reader.Failed()) return false;
						}
						record.DocumentReferences.push_back(std::move(reference));
					}
					if (!ReadPath(reader, record.BeforeReference) || !ReadPath(reader, record.AfterReference))
						return false;
					const bool referenceProperty =
						record.Kind == CommandKind::Property &&
						record.PropertyType == static_cast<uint8_t>(engine::ecs::PropertyType::Reference);
					if ((record.SingleNodeDocument && record.Kind != CommandKind::Create &&
						 record.Kind != CommandKind::Destroy) ||
						(!record.SingleNodeDocument && !record.DocumentReferences.empty() &&
						 (version < SUBTREE_EDIT_VERSION || record.Kind != CommandKind::Create)) ||
						(!referenceProperty &&
						 (!record.BeforeReference.empty() || !record.AfterReference.empty())))
						return false;
				}
				if (version >= INCOMING_EDIT_VERSION) {
					const uint32_t incoming = reader.ReadUInt32();
					if (reader.Failed() || incoming > MAXIMUM_RECORDS) return false;
					record.IncomingReferences.reserve(incoming);
					for (uint32_t referenceIndex = 0; referenceIndex < incoming; ++referenceIndex) {
						EditRecord::IncomingReference reference;
						reference.Property = reader.ReadString();
						if (reader.Failed() || reference.Property.empty() ||
							!ReadPath(reader, reference.Owner) || reference.Owner.empty())
							return false;
						if (version == SUBTREE_EDIT_VERSION) reference.Item = reader.ReadUInt32();
						record.IncomingReferences.push_back(std::move(reference));
					}
					if (!record.IncomingReferences.empty() &&
						(record.Kind != CommandKind::Create ||
						 (version < SUBTREE_EDIT_VERSION && !record.SingleNodeDocument)))
						return false;
				}

				if (reader.Failed()) {
					return false;
				}
				records.push_back(std::move(record));
			}
			return true;
		}

		// The smallest subtree covering everything a waypoint touches.
		//
		// **One request per waypoint, not one per record.** A waypoint is
		// granted and applied whole - half of one is a state the author never
		// saw - so it takes one turn, and a waypoint spanning two models asks
		// for the smallest subtree that covers both. That is coarser than
		// asking per record and it is the only shape in which "applied whole"
		// and "took a turn" are the same statement.
		//
		// A create contends for where it is *going*: somebody holding a model
		// owns what gets put inside it.
		InstancePath CommonRoot(std::span<const EditRecord> records) {
			InstancePath root;
			bool first = true;

			for (const EditRecord &record : records) {
				if (record.Kind == CommandKind::UiDocumentImport) {
					for (const InstancePath &parent : record.UiImportParents) {
						if (first) {
							root = parent;
							first = false;
							continue;
						}
						size_t shared = 0;
						while (shared < root.size() && shared < parent.size() &&
							   root[shared] == parent[shared]) {
							shared++;
						}
						root.resize(shared);
					}
					continue;
				}
				const InstancePath &touched =
					record.Kind == CommandKind::Create ? record.OldParent : record.Subject;
				if (touched.empty()) {
					continue;
				}

				if (first) {
					root = touched;
					first = false;
				} else {
					size_t shared = 0;
					while (shared < root.size() && shared < touched.size() &&
						   root[shared] == touched[shared]) {
						shared++;
					}
					root.resize(shared);
				}

				// A reparent moves an instance *into* somewhere, so the
				// destination is part of what the turn has to cover.
				if (record.Kind == CommandKind::Reparent && !record.NewParent.empty()) {
					size_t shared = 0;
					while (shared < root.size() && shared < record.NewParent.size() &&
						   root[shared] == record.NewParent[shared]) {
						shared++;
					}
					root.resize(shared);
				}
			}

			return root;
		}

		// The world a name belongs to, or an invalid id.
		//
		// **By name, because a `WorldId` is an index into one process's
		// registry.** Two editors that created their worlds in a different
		// order hold the same scene under different handles, and a stream that
		// carried the number would apply an edit to whichever scene happened to
		// share it.
		WorldId WorldNamed(engine::world::Universe &universe, std::string_view name) {
			for (const WorldId world : universe.Worlds()) {
				if (universe.NameOf(world).Text() == name) {
					return world;
				}
			}
			return {};
		}
	}

	std::string CleanChatText(std::string_view text, size_t limit) {
		std::string cleaned;
		cleaned.reserve(std::min(text.size(), limit));
		for (const char raw : text) {
			const auto byte = static_cast<unsigned char>(raw);
			// Control characters, newlines included, would let one line pose as
			// several or move a terminal's cursor when somebody logs it.
			cleaned.push_back(byte < 0x20 || byte == 0x7f ? ' ' : raw);
		}
		const size_t first = cleaned.find_first_not_of(' ');
		if (first == std::string::npos) return {};
		cleaned.erase(0, first);
		cleaned.erase(cleaned.find_last_not_of(' ') + 1);
		if (cleaned.size() > limit) {
			size_t cut = limit;
			// Back off continuation bytes so a cut never splits a character.
			while (cut > 0 && (static_cast<unsigned char>(cleaned[cut]) & 0xC0) == 0x80)
				--cut;
			cleaned.resize(cut);
			cleaned.erase(cleaned.find_last_not_of(' ') + 1);
		}
		return cleaned;
	}

	std::vector<std::byte> EncodeMessage(const EditMessage &message) {
		engine::core::ByteWriter writer;
		const bool extended =
			message.Kind == EditFrame::Waypoint &&
			std::any_of(message.Records.begin(), message.Records.end(), [](const EditRecord &record) {
				return record.SingleNodeDocument || !record.DocumentReferences.empty() ||
					   (record.Kind == CommandKind::Property &&
						record.PropertyType == static_cast<uint8_t>(engine::ecs::PropertyType::Reference));
			});
		const bool incoming =
			message.Kind == EditFrame::Waypoint &&
			std::any_of(message.Records.begin(), message.Records.end(), [](const EditRecord &record) {
				return !record.IncomingReferences.empty();
			});
		const bool subtree = message.Kind == EditFrame::Waypoint &&
							 std::any_of(message.Records.begin(), message.Records.end(), SubtreeReferences);
		const bool v5 = message.Kind == EditFrame::V5Hello || message.Kind == EditFrame::V5Welcome;
		const uint16_t version = v5			? HANDSHAKE_VERSION
								 : subtree	? SUBTREE_EDIT_VERSION
								 : incoming ? INCOMING_EDIT_VERSION
								 : extended ? EDIT_VERSION
											: LEGACY_EDIT_VERSION;
		writer.WriteUInt32(EDIT_MAGIC);
		writer.WriteUInt16(version);
		writer.WriteUInt8(static_cast<uint8_t>(message.Kind));

		switch (message.Kind) {
		case EditFrame::V5Hello:
			writer.WriteRaw(message.GuestSession.Value.data(), message.GuestSession.Value.size());
			break;
		case EditFrame::V5Welcome:
			writer.WriteRaw(message.GuestSession.Value.data(), message.GuestSession.Value.size());
			writer.WriteRaw(message.HostSession.Value.data(), message.HostSession.Value.size());
			break;
		case EditFrame::Request:
		case EditFrame::Release:
		case EditFrame::Granted:
			WritePath(writer, message.Subject);
			break;

		case EditFrame::Welcome:
		case EditFrame::PresenceGone:
			writer.WriteUInt32(message.Holder);
			break;

		case EditFrame::Hello:
			break;

		case EditFrame::Locks:
			writer.WriteUInt32(static_cast<uint32_t>(message.Locks.size()));
			for (const Lease &lease : message.Locks) {
				WritePath(writer, lease.Subject);
				writer.WriteUInt32(lease.Holder);
			}
			break;

		case EditFrame::Presence:
			WritePresence(
				writer,
				message.Holder,
				message.DisplayName,
				message.PresenceWorld,
				message.PresencePosition,
				message.PresenceSelection
			);
			break;

		case EditFrame::PresenceBatch:
			writer.WriteUInt32(static_cast<uint32_t>(message.Presences.size()));
			for (const RemotePresence &view : message.Presences) {
				if (!view.PositionOnly) {
					writer.WriteUInt8(1);
					WritePresence(
						writer, view.Editor, view.DisplayName, view.World, view.Position, view.Selection
					);
					continue;
				}
				writer.WriteUInt8(0);
				writer.WriteUInt32(view.Editor);
				writer.WriteFloat(view.Position.X);
				writer.WriteFloat(view.Position.Y);
				writer.WriteFloat(view.Position.Z);
			}
			break;

		case EditFrame::Chat:
			writer.WriteUInt32(message.Chat.Author);
			writer.WriteString(message.Chat.Name);
			writer.WriteString(message.Chat.Text);
			writer.WriteUInt64(message.Chat.SentAtUnixSeconds);
			break;

		case EditFrame::TeamTest:
			writer.WriteUInt8(static_cast<uint8_t>(message.Test.State));
			writer.WriteUInt16(message.Test.Port);
			writer.WriteUInt32(message.Test.Generation);
			writer.WriteRaw(message.Test.Secret.data(), message.Test.Secret.size());
			writer.WriteRaw(message.Test.Publisher.data(), message.Test.Publisher.size());
			break;

		case EditFrame::TeamTestRequest:
			writer.WriteString(message.DisplayName);
			break;

		case EditFrame::Waypoint:
			WriteRecords(writer, message.Records, version);
			break;
		}

		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	std::vector<std::byte> EncodeEdits(std::span<const EditRecord> records) {
		EditMessage message;
		message.Kind = EditFrame::Waypoint;
		message.Records.assign(records.begin(), records.end());
		return EncodeMessage(message);
	}

	std::optional<EditMessage> DecodeMessage(std::span<const std::byte> bytes) {
		engine::core::ByteReader reader(bytes);
		if (reader.ReadUInt32() != EDIT_MAGIC) {
			return std::nullopt;
		}
		const uint16_t version = reader.ReadUInt16();
		if (version != EDIT_VERSION && version != LEGACY_EDIT_VERSION && version != HANDSHAKE_VERSION &&
			version != INCOMING_EDIT_VERSION && version != SUBTREE_EDIT_VERSION)
			return std::nullopt;

		const uint8_t kind = reader.ReadUInt8();
		if (reader.Failed() || kind > static_cast<uint8_t>(EditFrame::PresenceBatch)) {
			return std::nullopt;
		}
		const bool v5 = kind == static_cast<uint8_t>(EditFrame::V5Hello) ||
						kind == static_cast<uint8_t>(EditFrame::V5Welcome);
		if ((version == HANDSHAKE_VERSION) != v5) return std::nullopt;
		if (version >= INCOMING_EDIT_VERSION && kind != static_cast<uint8_t>(EditFrame::Waypoint))
			return std::nullopt;

		EditMessage message;
		message.Kind = static_cast<EditFrame>(kind);

		switch (message.Kind) {
		case EditFrame::V5Hello:
		case EditFrame::V5Welcome: {
			const auto guest = reader.ReadRawView(network::SessionId::BYTES);
			if (reader.Failed()) return std::nullopt;
			std::copy(guest.begin(), guest.end(), message.GuestSession.Value.begin());
			if (!message.GuestSession.IsValid()) return std::nullopt;
			if (message.Kind == EditFrame::V5Welcome) {
				const auto host = reader.ReadRawView(network::SessionId::BYTES);
				if (reader.Failed()) return std::nullopt;
				std::copy(host.begin(), host.end(), message.HostSession.Value.begin());
				if (!message.HostSession.IsValid()) return std::nullopt;
			}
			break;
		}
		case EditFrame::Request:
		case EditFrame::Release:
		case EditFrame::Granted:
			if (!ReadPath(reader, message.Subject)) {
				return std::nullopt;
			}
			break;

		case EditFrame::Welcome:
		case EditFrame::PresenceGone:
			message.Holder = reader.ReadUInt32();
			break;

		case EditFrame::Hello:
			break;

		case EditFrame::Locks: {
			const uint32_t count = reader.ReadUInt32();
			// The same bound the table itself keeps, checked before anything is
			// reserved: a length field is what somebody writes to make a peer
			// allocate.
			if (reader.Failed() || count > MAXIMUM_LOCKS) {
				return std::nullopt;
			}
			message.Locks.reserve(count);
			for (uint32_t index = 0; index < count; ++index) {
				Lease lease;
				if (!ReadPath(reader, lease.Subject)) {
					return std::nullopt;
				}
				lease.Holder = reader.ReadUInt32();
				if (reader.Failed()) {
					return std::nullopt;
				}
				// **A guest's copy never expires on its own.** It is a picture
				// of what the host said, replaced whole by the next one; giving
				// it a deadline off this machine's clock would have it lapse at
				// a moment the host never chose.
				lease.ExpiresAtSeconds = 0.0;
				message.Locks.push_back(std::move(lease));
			}
			break;
		}

		case EditFrame::Presence: {
			RemotePresence view;
			if (!ReadPresence(reader, view)) return std::nullopt;
			message.Holder = view.Editor;
			message.DisplayName = std::move(view.DisplayName);
			message.PresenceWorld = std::move(view.World);
			message.PresencePosition = view.Position;
			message.PresenceSelection = std::move(view.Selection);
			break;
		}

		case EditFrame::PresenceBatch: {
			const uint32_t count = reader.ReadUInt32();
			if (reader.Failed() || count > MAXIMUM_PRESENCE_BATCH) return std::nullopt;
			message.Presences.reserve(count);
			for (uint32_t index = 0; index < count; ++index) {
				RemotePresence view;
				const uint8_t full = reader.ReadUInt8();
				if (reader.Failed() || full > 1) return std::nullopt;
				if (full == 1) {
					if (!ReadPresence(reader, view)) return std::nullopt;
				} else {
					view.PositionOnly = true;
					view.Editor = reader.ReadUInt32();
					view.Position.X = reader.ReadFloat();
					view.Position.Y = reader.ReadFloat();
					view.Position.Z = reader.ReadFloat();
					if (reader.Failed() || !std::isfinite(view.Position.X) ||
						!std::isfinite(view.Position.Y) || !std::isfinite(view.Position.Z))
						return std::nullopt;
				}
				message.Presences.push_back(std::move(view));
			}
			break;
		}

		case EditFrame::Chat: {
			message.Chat.Author = reader.ReadUInt32();
			const std::string_view name = reader.ReadString();
			const std::string_view text = reader.ReadString();
			message.Chat.SentAtUnixSeconds = reader.ReadUInt64();
			// Refused rather than cut: a peer running this build never sends
			// more, so an oversized line is somebody else's bytes.
			if (reader.Failed() || name.size() > MAXIMUM_DISPLAY_NAME_BYTES ||
				text.size() > MAXIMUM_CHAT_BYTES)
				return std::nullopt;
			message.Chat.Name = CleanChatText(name, MAXIMUM_DISPLAY_NAME_BYTES);
			message.Chat.Text = CleanChatText(text);
			if (message.Chat.Text.empty()) return std::nullopt;
			break;
		}

		case EditFrame::TeamTest: {
			const uint8_t state = reader.ReadUInt8();
			message.Test.Port = reader.ReadUInt16();
			message.Test.Generation = reader.ReadUInt32();
			if (!reader.ReadRaw(message.Test.Secret.data(), message.Test.Secret.size()) ||
				!reader.ReadRaw(message.Test.Publisher.data(), message.Test.Publisher.size()) ||
				reader.Failed() || state > static_cast<uint8_t>(TeamTestState::Running))
				return std::nullopt;
			message.Test.State = static_cast<TeamTestState>(state);
			if (message.Test.State != TeamTestState::Stopped && message.Test.Port == 0) return std::nullopt;
			break;
		}

		case EditFrame::TeamTestRequest: {
			const std::string_view name = reader.ReadString();
			if (reader.Failed() || name.size() > MAXIMUM_DISPLAY_NAME_BYTES) return std::nullopt;
			message.DisplayName = CleanChatText(name, MAXIMUM_DISPLAY_NAME_BYTES);
			break;
		}

		case EditFrame::Waypoint:
			if (!ReadRecords(reader, message.Records, version)) {
				return std::nullopt;
			}
			break;
		}

		if (reader.Failed() || reader.Remaining() != 0) {
			// Trailing bytes are a refusal. A frame whose fields ended before
			// its bytes did is one somebody appended to.
			return std::nullopt;
		}
		return message;
	}

	std::optional<std::vector<EditRecord>> DecodeEdits(std::span<const std::byte> bytes) {
		std::optional<EditMessage> message = DecodeMessage(bytes);
		if (!message || message->Kind != EditFrame::Waypoint) {
			return std::nullopt;
		}
		return std::move(message->Records);
	}

	namespace {
		// Names what a created subtree refers to outside its document. A path two
		// instances share is left out: the subtree is worth more than its look.
		void DescribeSubtreeReferences(
			CommandLog &log, const Store &store, const Command &command, EditRecord &record
		) {
			size_t lost = 0;
			for (const auto &reference : command.DocumentReferences) {
				if (reference.TargetPath.empty() || !reference.TargetPathUnique ||
					record.DocumentReferences.size() >= MAXIMUM_RECORDS) {
					++lost;
					continue;
				}
				record.DocumentReferences.push_back(
					{std::string(reference.Property.Text()),
					 reference.TargetPath,
					 reference.Item,
					 std::string(reference.Component.Text())}
				);
			}
			for (const auto &reference : command.IncomingReferences) {
				const Entity owner = log.Resolve(reference.Owner);
				if (record.IncomingReferences.size() >= MAXIMUM_MATERIAL_USERS) {
					++lost;
					continue;
				}
				const InstancePath path = PathOf(store, owner);
				if (path.empty() || ResolveUniquePath(store, path) != owner) {
					++lost;
					continue;
				}
				record.IncomingReferences.push_back(
					{std::string(reference.Property.Text()), path, reference.Item}
				);
			}
			if (lost > 0)
				ENGINE_WARN(
					"team create: '{}' reaches the other editors without {} reference(s): their names are "
					"not "
					"unique, or there are too many",
					command.Description,
					lost
				);
		}
	}

	std::vector<EditRecord>
	DescribeEdits(CommandLog &log, engine::world::Universe &universe, std::span<const Command> commands) {
		std::vector<EditRecord> records;
		records.reserve(commands.size());
		const bool rawWaypoint = std::any_of(commands.begin(), commands.end(), [](const Command &command) {
			return command.SingleNodeDocument;
		});

		for (const Command &command : commands) {
			// Procedural authority, rendering profile, attribute, physics table, plant and ground history are
			// edits local to this editor and not part of the peer protocol.
			if (command.Kind == CommandKind::ProceduralAuthority ||
				command.Kind == CommandKind::RenderingProfile || command.Kind == CommandKind::Attribute ||
				command.Kind == CommandKind::WorldPhysics || command.Kind == CommandKind::Foliage ||
				command.Kind == CommandKind::Terrain) {
				continue;
			}
			if (!command.World.IsValid()) {
				continue;
			}

			EditRecord record;
			record.Kind = command.Kind;
			record.World = universe.NameOf(command.World).Text();
			record.Document = command.Document;
			record.Property = command.Property.Text();
			record.PropertyType = static_cast<uint8_t>(command.After.Type);
			record.Before = engine::game::FormatValue(command.Before);
			record.After = engine::game::FormatValue(command.After);
			record.Description = command.Description;
			record.UiDocument = command.Import.Encoded;
			record.SingleNodeDocument = command.SingleNodeDocument;

			// The paths are read out of the store while the instances still
			// exist, which is why this runs from `Watcher::Committed` and not
			// from a queue drained later.
			bool usable = true;
			universe.Enter(command.World, [&](Store &store) {
				const Entity subject = log.Resolve(command.Subject);
				const Entity oldParent = log.Resolve(command.OldParent);
				const Entity newParent = log.Resolve(command.NewParent);

				if (command.Kind == CommandKind::UiDocumentImport) {
					for (const EditId id : command.Import.Parents) {
						const InstancePath parent = PathOf(store, log.Resolve(id));
						if (parent.empty()) {
							usable = false;
							return;
						}
						record.UiImportParents.push_back(parent);
					}
					usable = !record.UiDocument.empty() && !command.Import.Roots.empty() &&
							 record.UiImportParents.size() == command.Import.Roots.size();
					return;
				}

				// Prepared destruction retains its subject's path before mutation.
				record.Subject =
					command.PublicationSubject.empty() ? PathOf(store, subject) : command.PublicationSubject;
				record.OldParent = PathOf(store, oldParent);
				record.NewParent = PathOf(store, newParent);
				if (command.Kind == CommandKind::Property &&
					command.After.Type == engine::ecs::PropertyType::Reference) {
					record.BeforeReference = PathOf(store, log.Resolve(command.BeforeReference));
					record.AfterReference = PathOf(store, log.Resolve(command.AfterReference));
					if ((command.BeforeReference && record.BeforeReference.empty()) ||
						(command.AfterReference && record.AfterReference.empty()))
						usable = false;
				}
				if (!command.SingleNodeDocument && command.Kind == CommandKind::Create)
					DescribeSubtreeReferences(log, store, command, record);
				if (command.SingleNodeDocument)
					for (const auto &reference : command.DocumentReferences) {
						const InstancePath target = reference.TargetPath.empty()
														? PathOf(store, log.Resolve(reference.Target))
														: reference.TargetPath;
						if (target.empty()) {
							usable = false;
							return;
						}
						record.DocumentReferences.push_back({std::string(reference.Property.Text()), target});
					}
				// Only a rebuild restores references into itself; a destroy clears them.
				if (command.Kind == CommandKind::Create && command.SingleNodeDocument) {
					for (const auto &reference : command.IncomingReferences) {
						const Entity owner = log.Resolve(reference.Owner);
						const InstancePath path =
							store.Alive(owner) ? PathOf(store, owner) : InstancePath(reference.OwnerPath);
						if (path.empty()) {
							usable = false;
							return;
						}
						record.IncomingReferences.push_back({std::string(reference.Property.Text()), path});
					}
				}

				// A create rebuilds from its document under `OldParent`, so the
				// subject's own path is not needed at the far end; everything
				// else has to name something that already exists there.
				if (command.Kind != CommandKind::Create && record.Subject.empty()) {
					usable = false;
				}
			});

			const bool carriesReferences =
				(command.Kind == CommandKind::Property &&
				 command.After.Type == engine::ecs::PropertyType::Reference) ||
				(command.SingleNodeDocument &&
				 (!command.DocumentReferences.empty() || !record.IncomingReferences.empty()));
			if (!usable) {
				if (carriesReferences || rawWaypoint) {
					ENGINE_WARN(
						"team create: reference edit '{}' has an unavailable path", command.Description
					);
					return {};
				}
				continue;
			}
			if (carriesReferences || rawWaypoint) {
				bool unique = true;
				universe.Enter(command.World, [&](Store &store) {
					if (command.Kind != CommandKind::Create) {
						const bool subjectUnique =
							command.PublicationSubject.empty()
								? ResolveUniquePath(store, record.Subject) == log.Resolve(command.Subject)
								: command.PublicationSubjectUnique;
						if (!subjectUnique) unique = false;
					}
					if (command.BeforeReference && ResolveUniquePath(store, record.BeforeReference) !=
													   log.Resolve(command.BeforeReference))
						unique = false;
					if (command.AfterReference && ResolveUniquePath(store, record.AfterReference) !=
													  log.Resolve(command.AfterReference))
						unique = false;
					for (size_t index = 0;
						 command.SingleNodeDocument && index < command.DocumentReferences.size();
						 ++index) {
						const auto &reference = command.DocumentReferences[index];
						const bool targetUnique =
							reference.TargetPath.empty()
								? ResolveUniquePath(store, record.DocumentReferences[index].Target) ==
									  log.Resolve(reference.Target)
								: reference.TargetPathUnique;
						if (!targetUnique) unique = false;
					}
					for (const auto &reference : record.IncomingReferences)
						if (command.SingleNodeDocument &&
							ResolveUniquePath(store, reference.Owner) == NULL_ENTITY)
							unique = false;
				});
				if (!unique) {
					ENGINE_WARN(
						"team create: reference edit '{}' has an ambiguous or unavailable path",
						command.Description
					);
					return {};
				}
			}
			records.push_back(std::move(record));
		}

		return records;
	}

	static size_t ApplyEditsChecked(
		CommandLog &log,
		engine::world::Universe &universe,
		std::span<const EditRecord> records,
		bool &rejected
	) {
		rejected = false;
		// A strict waypoint that fails part way is reversed, so it lands whole or
		// not at all.
		std::vector<Command> applied;
		applied.reserve(records.size());
		const auto reject = [&]() -> size_t {
			log.RevertForeign(applied);
			rejected = true;
			return 0;
		};
		const bool rawWaypoint = std::any_of(records.begin(), records.end(), [](const EditRecord &record) {
			return record.SingleNodeDocument;
		});

		enum class Prepared : uint8_t { Ready, Skip, Unresolved, Reject };
		const auto strictRecord = [&](const EditRecord &record) {
			return rawWaypoint ||
				   (record.Kind == CommandKind::Property &&
					record.PropertyType == static_cast<uint8_t>(engine::ecs::PropertyType::Reference)) ||
				   (record.SingleNodeDocument &&
					(!record.DocumentReferences.empty() || !record.IncomingReferences.empty()));
		};
		// Builds the local command for one record, resolving its paths now.
		// The `last` try lets a subtree land without the references that still name
		// nothing.
		const auto prepare = [&](const EditRecord &record, Command &command, bool last) -> Prepared {
			if (rawWaypoint && record.Kind == CommandKind::Create) {
				std::string error;
				if (!engine::game::ValidateInstanceDocument(record.Document, error)) {
					ENGINE_WARN(
						"team create: invalid instance document in '{}': {}", record.Description, error
					);
					return Prepared::Reject;
				}
			}
			const WorldId world = WorldNamed(universe, record.World);
			if (!world.IsValid()) {
				if (rawWaypoint) return Prepared::Reject;
				// A scene this editor does not have. Dropped rather than
				// created: a stream that conjured a world would have two
				// editors disagreeing about what the project contains, and the
				// place to fix that is the join rather than each edit.
				return Prepared::Skip;
			}

			engine::gui::UiDocument imported;
			if (record.Kind == CommandKind::UiDocumentImport) {
				engine::core::ByteReader reader(record.UiDocument);
				engine::gui::DocumentReport report;
				if (!engine::gui::DecodeDocument(reader, imported, report) || imported.Roots.empty() ||
					record.UiImportParents.empty() ||
					record.UiImportParents.size() != imported.Roots.size()) {
					if (rawWaypoint) return Prepared::Reject;
					return Prepared::Skip;
				}
			}

			command = Command{};
			command.Kind = record.Kind;
			command.World = world;
			command.Document = record.Document;
			command.SingleNodeDocument = record.SingleNodeDocument;
			command.Property = engine::core::Name(record.Property);
			command.Description = record.Description;

			if (record.Kind == CommandKind::Property) {
				const auto type = static_cast<engine::ecs::PropertyType>(record.PropertyType);
				std::string reason;
				if (type == engine::ecs::PropertyType::Reference) {
					command.Before.Type = type;
					command.After.Type = type;
				} else if (!engine::game::ParseValue(type, record.Before, command.Before, reason) ||
						   !engine::game::ParseValue(type, record.After, command.After, reason)) {
					ENGINE_WARN("team create: could not read '{}': {}", record.Description, reason);
					if (rawWaypoint) return Prepared::Reject;
					return Prepared::Skip;
				}
			}

			// **Every id here is this log's own.** The sender's are one process's
			// names for its own instances - see `EditStream.hpp`.
			bool usable = true;
			universe.Enter(world, [&](Store &store) {
				const auto track = [&](const InstancePath &path, EditId &out, bool required) {
					if (path.empty()) {
						// A root-level instance has no parent, which is a
						// legitimate answer rather than a missing one.
						out = EditId{};
						return !required;
					}
					const bool referenceRecord =
						(record.Kind == CommandKind::Property &&
						 record.PropertyType == static_cast<uint8_t>(engine::ecs::PropertyType::Reference)) ||
						(record.SingleNodeDocument && !record.DocumentReferences.empty());
					const Entity found = (referenceRecord || rawWaypoint) ? ResolveUniquePath(store, path)
																		  : ResolvePath(store, path);
					if (found == NULL_ENTITY) {
						return !required;
					}
					out = log.Track(world, found);
					return true;
				};

				if (record.Kind == CommandKind::UiDocumentImport) {
					command.Import.Encoded = record.UiDocument;
					for (const InstancePath &parent : record.UiImportParents) {
						EditId parentId;
						if (!track(parent, parentId, true)) {
							usable = false;
							return;
						}
						command.Import.Parents.push_back(parentId);
					}
					for (size_t index = 0; index < imported.Roots.size(); ++index)
						command.Import.Roots.push_back(log.Mint());
					for (size_t index = 0; index < imported.Themes.size(); ++index)
						command.Import.Themes.push_back(log.Mint());
					command.Subject = command.Import.Roots.front();
					command.OldParent = command.Import.Parents.front();
					return;
				}

				if (record.Kind == CommandKind::Create) {
					// Nothing to resolve: the subject does not exist here yet.
					// A fresh id, which applying binds to whatever the
					// rebuild produces - so a later record naming the same
					// instance resolves it by path and tracks the same entity.
					command.Subject = log.Mint();
				} else if (!track(record.Subject, command.Subject, true)) {
					usable = false;
					return;
				}

				// A create and a destroy hang their rebuild under this, so a
				// parent that does not resolve is a subtree rebuilt as a root
				// rather than a refusal - `CommandLog::Apply` already makes
				// that choice and this must not make a different one.
				const bool referenceRecord =
					(record.Kind == CommandKind::Property &&
					 record.PropertyType == static_cast<uint8_t>(engine::ecs::PropertyType::Reference)) ||
					(record.SingleNodeDocument && !record.DocumentReferences.empty());
				if (!track(
						record.OldParent,
						command.OldParent,
						(referenceRecord || rawWaypoint) && !record.OldParent.empty()
					) ||
					!track(
						record.NewParent,
						command.NewParent,
						(referenceRecord || rawWaypoint) && !record.NewParent.empty()
					)) {
					usable = false;
					return;
				}
				if (record.Kind == CommandKind::Property &&
					command.After.Type == engine::ecs::PropertyType::Reference &&
					(!track(record.BeforeReference, command.BeforeReference, false) ||
					 !track(record.AfterReference, command.AfterReference, false) ||
					 (!record.BeforeReference.empty() && !command.BeforeReference) ||
					 (!record.AfterReference.empty() && !command.AfterReference))) {
					usable = false;
					return;
				}
				for (const auto &reference : record.DocumentReferences) {
					EditId target;
					if (!record.SingleNodeDocument) {
						const Entity found = ResolveUniquePath(store, reference.Target);
						if (found != NULL_ENTITY)
							target = log.Track(world, found);
						else if (last) {
							ENGINE_WARN(
								"team create: '{}' landed without its {}",
								record.Description,
								reference.Property
							);
							continue;
						}
					} else {
						(void)track(reference.Target, target, true);
					}
					if (!target) {
						usable = false;
						return;
					}
					command.DocumentReferences.push_back(
						{engine::core::Name(reference.Property),
						 target,
						 {},
						 false,
						 reference.Item,
						 reference.Component.empty() ? engine::core::Name{}
													 : engine::core::Name(reference.Component)}
					);
				}
				for (const auto &reference : record.IncomingReferences) {
					EditId owner;
					if (!record.SingleNodeDocument) {
						const Entity found = ResolveUniquePath(store, reference.Owner);
						if (found == NULL_ENTITY && last) continue;
						if (found != NULL_ENTITY) owner = log.Track(world, found);
					} else {
						(void)track(reference.Owner, owner, true);
					}
					if (!owner) {
						usable = false;
						return;
					}
					command.IncomingReferences.push_back(
						{owner, engine::core::Name(reference.Property), {}, reference.Item}
					);
				}
			});

			return usable ? Prepared::Ready : Prepared::Unresolved;
		};

		// Every path names the world before this waypoint. A path that names
		// nothing there may name what an earlier record creates, so it is tried
		// again once that record has landed.
		std::vector<Command> commands(records.size());
		std::vector<Prepared> states(records.size());
		for (size_t index = 0; index < records.size(); ++index) {
			states[index] = prepare(records[index], commands[index], false);
			if (states[index] == Prepared::Reject) return reject();
		}
		for (size_t index = 0; index < records.size(); ++index) {
			const EditRecord &record = records[index];
			if (states[index] == Prepared::Unresolved) states[index] = prepare(record, commands[index], true);
			if (states[index] == Prepared::Reject) return reject();
			if (states[index] == Prepared::Skip) continue;
			const bool strict = strictRecord(record);
			if (states[index] == Prepared::Unresolved) {
				if (strict) {
					ENGINE_WARN(
						"team create: reference edit '{}' has an ambiguous or unavailable path",
						record.Description
					);
					return reject();
				}
				continue;
			}
			if (log.ApplyForeignCommand(commands[index])) {
				applied.push_back(std::move(commands[index]));
			} else if (strict) {
				ENGINE_WARN("team create: reference edit '{}' could not be applied", record.Description);
				return reject();
			}
		}

		return applied.size();
	}

	size_t
	ApplyEdits(CommandLog &log, engine::world::Universe &universe, std::span<const EditRecord> records) {
		bool rejected = false;
		return ApplyEditsChecked(log, universe, records, rejected);
	}

	// -------------------------------------------------------------------------
	// The session
	// -------------------------------------------------------------------------

	std::unique_ptr<EditStream> EditStream::Host(
		engine::net::Transport &transport,
		CommandLog &log,
		engine::world::Universe &universe,
		uint16_t editorLimit,
		const network::SessionKey *accessKey,
		bool enableV5Handshake
	) {
		// **QUIC by default, which is `ListenerSettings`'s own default and not a
		// choice made here.** The studio has one host path and one join path and
		// both go through `SessionPort`, so what the editor gets is whatever the
		// engine's listener serves - there is no second transport decision to
		// keep in step. A host with no operator key draws an ephemeral identity;
		// see `ListenerSettings::Quic`.
		engine::replication::ListenerSettings serving;
		serving.Session = EditSession();
		// The ceiling is the one the edit session already stated, and it
		// survives above the congestion controller rather than instead of it.
		serving.Quic.BytesPerTick = serving.Session.Link.BytesPerTick;

		std::unique_ptr<EditStream> stream(new EditStream(log, universe));
		stream->V5Enabled = enableV5Handshake;
		if (enableV5Handshake) {
			stream->V5LocalSession = network::SessionId::Draw();
			if (!stream->V5LocalSession.IsValid()) return nullptr;
		}
		stream->EditorLimit = editorLimit;
		if (accessKey != nullptr) {
			stream->ServerIdentity = DeriveIdentity(*accessKey, SERVER_IDENTITY_DOMAIN);
			std::optional<engine::assets::SigningKey> expectedClient =
				DeriveIdentity(*accessKey, CLIENT_IDENTITY_DOMAIN);
			if (!stream->ServerIdentity || !expectedClient) {
				return nullptr;
			}

			stream->RequiredClientIdentity = expectedClient->Public();
			serving.Quic.Connection.Tls.Seed = accessKey->Tag(BytesOf(SERVER_IDENTITY_DOMAIN));
			serving.Quic.Connection.Tls.HasSeed = true;
			stream->Private = true;
		}
		stream->Server = std::make_unique<engine::replication::Listener>(transport, serving);
		if (stream->Private) {
			stream->Server->SetIdentity(&*stream->ServerIdentity);
			const engine::assets::PublicKey required = *stream->RequiredClientIdentity;
			stream->Server->SetClientPolicy(
				[required](engine::replication::ClientId, const engine::assets::PublicKey &claimed) {
					return claimed == required;
				}
			);
			stream->Server->RequireClientIdentity(true);
		}

		EditStream *self = stream.get();
		stream->Server->OnDropped([self](engine::replication::ClientId client) { self->Forget(client); });
		stream->Server->OnUserMessage(
			[self](engine::replication::ClientId from, std::span<const std::byte> payload) {
				if (self->Private) {
					const std::optional<engine::assets::PublicKey> identity = self->Server->IdentityOf(from);
					if (!identity || !self->RequiredClientIdentity ||
						*identity != *self->RequiredClientIdentity) {
						return;
					}
				}
				// The host's clock at the moment it polled. Passed down rather
				// than read here, for the module rule every layer under this
				// one keeps.
				self->Receive(payload, self->PollingAt, from);
			}
		);
		return stream;
	}

	std::unique_ptr<EditStream> EditStream::Join(
		engine::net::Transport &transport,
		const engine::net::Endpoint &host,
		double nowSeconds,
		CommandLog &log,
		engine::world::Universe &universe,
		const network::SessionKey *accessKey,
		bool enableV5Handshake
	) {
		std::unique_ptr<EditStream> stream(new EditStream(log, universe));
		stream->V5Enabled = enableV5Handshake;
		if (enableV5Handshake) {
			stream->V5LocalSession = network::SessionId::Draw();
			if (!stream->V5LocalSession.IsValid()) return nullptr;
		}
		stream->Unused = std::make_unique<Store>("teamcreate.unused");
		// No transport choice here either: the connector opens with QUIC and
		// falls back if the host refuses. An editor joining another editor has
		// no advert in hand at this point - `Join` takes an address - so it pays
		// the refusal round trip in the case where the host is on the old wire.
		engine::replication::ConnectorSettings joining;
		joining.Session = EditSession();
		joining.Quic.BytesPerTick = joining.Session.Link.BytesPerTick;
		if (accessKey != nullptr) {
			stream->ServerIdentity = DeriveIdentity(*accessKey, SERVER_IDENTITY_DOMAIN);
			stream->ClientIdentity = DeriveIdentity(*accessKey, CLIENT_IDENTITY_DOMAIN);
			if (!stream->ServerIdentity || !stream->ClientIdentity) {
				return nullptr;
			}
			joining.ServerIdentity = stream->ServerIdentity->Public();
			joining.ClientIdentity = &*stream->ClientIdentity;
			stream->Private = true;
		}
		stream->Client =
			std::make_unique<engine::replication::Connector>(transport, host, nowSeconds, joining);

		EditStream *self = stream.get();
		stream->Client->OnUserMessage([self](std::span<const std::byte> payload) {
			self->Receive(payload, self->PollingAt, {});
		});
		return stream;
	}

	EditStream::~EditStream() = default;

	bool EditStream::Connected() const {
		// A host needs nobody's permission to edit its own document.
		// A guest is connected only after the host's edit-stream welcome. Transport
		// admission alone does not prove a private host accepted its identity.
		return Server != nullptr || (Client != nullptr && Client->Live() && Me != HOST_EDITOR);
	}

	size_t EditStream::Editors() const {
		if (Server != nullptr) {
			return Members.size() + 1;
		}
		return Connected() ? 2 : 1;
	}

	bool EditStream::Publish(uint64_t waypoint, std::span<const Command> commands, double nowSeconds) {
		(void)waypoint;
		if (commands.empty() || Worlds == nullptr || Log == nullptr) {
			return false;
		}

		// Described now, while the instances the commands name still exist - a
		// delete's subject is gone by the time a queued turn comes round.
		const std::vector<EditRecord> records = DescribeEdits(*Log, *Worlds, commands);
		if (records.empty()) {
			return false;
		}

		Held held;
		held.Subject = CommonRoot(records);
		held.Payload = EncodeEdits(records);
		held.Records = records;
		for (const Command &command : commands)
			if (command.Kind == CommandKind::Create)
				held.Created.emplace_back(command.World, command.Subject);
		held.AskedAtSeconds = nowSeconds;

		if (Server != nullptr) {
			// The host asks its own table, which answers immediately - there is
			// nobody to ask. It is not exempt from the queue, though: a host
			// that could edit through somebody else's turn would make the whole
			// thing advisory.
			const Turn turn = Holds.Request(held.Subject, HOST_EDITOR, nowSeconds);
			if (turn == Turn::Granted) {
				Broadcast(held.Payload, nowSeconds);
				Tally.Sent++;
				for (const Waiting &woken : Holds.Release(held.Subject, HOST_EDITOR, nowSeconds)) {
					Grant(woken.Holder, woken.Subject, nowSeconds);
				}
				PublishLocks(nowSeconds);
				return true;
			}

			// Queued behind somebody. Kept and sent when the turn arrives,
			// which is what makes this lossless: the edit lands on top of
			// theirs rather than being thrown away.
			Pending.push_back(std::move(held));
			Tally.Queued++;
			PublishLocks(nowSeconds);
			return true;
		}

		if (Client == nullptr) {
			Tally.Undelivered++;
			return false;
		}

		// A guest asks and waits for the grant. **The person does not wait** -
		// the edit is already applied at this machine; what waits is the
		// message.
		//
		// **Held first, and asked for second.** A request the link would not
		// take is a reason to ask again, not a reason to lose the edit: the
		// retry in `Pump` picks it up, and the whole point of the queue is that
		// nobody's work is thrown away.
		EditMessage request;
		request.Kind = EditFrame::Request;
		request.Subject = held.Subject;
		if (!Client->SendUser(EncodeMessage(request), nowSeconds)) {
			Tally.Undelivered++;
			// Asked for again a retry from now rather than immediately, so a
			// link that is briefly full is not hammered.
			held.AskedAtSeconds = nowSeconds;
		}

		Pending.push_back(std::move(held));
		Tally.Queued++;
		return true;
	}

	void EditStream::PublishPresence(const RemotePresence &presence, double nowSeconds) {
		if (!Connected()) return;
		// **An unchanged view is not news.** The editor offers its view ten
		// times a second whether or not anything moved, and an idle session
		// is most of a session.
		if (PresenceSent && SameView(*PresenceSent, presence)) return;

		if (Server != nullptr) {
			// The host's own view rides the next batch with everybody else's.
			PresenceSent = presence;
			PresenceSent->Editor = HOST_EDITOR;
			if (std::find(PresenceChanged.begin(), PresenceChanged.end(), HOST_EDITOR) ==
				PresenceChanged.end())
				PresenceChanged.push_back(HOST_EDITOR);
			return;
		}
		if (Client == nullptr) return;

		EditMessage message;
		message.Kind = EditFrame::Presence;
		message.Holder = Me;
		message.DisplayName = presence.DisplayName;
		message.PresenceWorld = presence.World;
		message.PresencePosition = presence.Position;
		message.PresenceSelection = presence.Selection;
		if (Client->SendUser(EncodeMessage(message), nowSeconds)) PresenceSent = presence;
	}

	void EditStream::Adopt(RemotePresence presence) {
		const auto found = std::find_if(
			Presences.begin(), Presences.end(), [editor = presence.Editor](const RemotePresence &held) {
				return held.Editor == editor;
			}
		);
		if (found == Presences.end())
			Presences.push_back(std::move(presence));
		else
			*found = std::move(presence);
	}

	void EditStream::FlushPresences(double nowSeconds) {
		if (Server == nullptr || PresenceChanged.empty()) return;
		if (PresenceFlushedAt >= 0.0 && nowSeconds - PresenceFlushedAt < PRESENCE_BATCH_SECONDS) return;

		// **One message per guest per cadence, whoever moved.** Relaying each
		// view as it arrived cost the host a send per editor per editor per
		// update. The batch goes to everybody whole, own view included; a
		// guest skips its own, which is cheaper than a batch per recipient.
		EditMessage batch;
		batch.Kind = EditFrame::PresenceBatch;
		const auto add = [&](RemotePresence view) {
			const auto last =
				std::find_if(Batched.begin(), Batched.end(), [&view](const RemotePresence &held) {
					return held.Editor == view.Editor;
				});
			if (last == Batched.end()) {
				Batched.push_back(view);
			} else {
				// Every guest holds the last batch, because the link is
				// reliable and ordered, so a position alone is enough.
				view.PositionOnly = last->DisplayName == view.DisplayName && last->World == view.World &&
									last->Selection == view.Selection;
				*last = view;
				last->PositionOnly = false;
			}
			batch.Presences.push_back(std::move(view));
		};
		for (const EditorId editor : PresenceChanged) {
			if (editor == HOST_EDITOR) {
				if (PresenceSent) add(*PresenceSent);
				continue;
			}
			for (const RemotePresence &view : Presences)
				if (view.Editor == editor) add(view);
		}
		PresenceChanged.clear();
		PresenceFlushedAt = nowSeconds;
		if (!batch.Presences.empty()) Broadcast(EncodeMessage(batch), nowSeconds);
	}

	bool EditStream::SendChat(
		std::string_view name, std::string_view text, uint64_t unixSeconds, double nowSeconds
	) {
		ChatLine line;
		line.Author = Me;
		line.Name = CleanChatText(name, MAXIMUM_DISPLAY_NAME_BYTES);
		line.Text = CleanChatText(text);
		line.SentAtUnixSeconds = unixSeconds;
		if (line.Text.empty() || !Connected()) return false;

		EditMessage message;
		message.Kind = EditFrame::Chat;
		message.Chat = line;
		const std::vector<std::byte> payload = EncodeMessage(message);
		if (Server != nullptr) {
			Broadcast(payload, nowSeconds);
		} else if (Client == nullptr || !Client->SendUser(payload, nowSeconds)) {
			return false;
		}
		Remember(std::move(line));
		return true;
	}

	void EditStream::Remember(ChatLine line) {
		if (ChatHistory.size() >= MAXIMUM_CHAT_HISTORY)
			ChatHistory.erase(
				ChatHistory.begin(), ChatHistory.begin() + (ChatHistory.size() - MAXIMUM_CHAT_HISTORY + 1)
			);
		ChatHistory.push_back(std::move(line));
		ChatTotal++;
	}

	bool EditStream::AllowChat(EditorId editor, double nowSeconds) {
		auto found =
			std::find_if(ChatAllowances.begin(), ChatAllowances.end(), [editor](const ChatAllowance &held) {
				return held.Editor == editor;
			});
		if (found == ChatAllowances.end()) {
			ChatAllowances.push_back({editor, CHAT_BURST, nowSeconds});
			found = ChatAllowances.end() - 1;
		}
		found->Tokens =
			std::min(CHAT_BURST, found->Tokens + (nowSeconds - found->RefilledAt) * CHAT_LINES_PER_SECOND);
		found->RefilledAt = nowSeconds;
		if (found->Tokens < 1.0) return false;
		found->Tokens -= 1.0;
		return true;
	}

	void EditStream::OfferTeamTest(const TeamTestOffer &offer, double nowSeconds) {
		if (Server == nullptr) return;
		Test = offer;
		EditMessage message;
		message.Kind = EditFrame::TeamTest;
		message.Test = offer;
		Broadcast(EncodeMessage(message), nowSeconds);
	}

	bool EditStream::RequestTeamTest(std::string_view name, double nowSeconds) {
		if (Client == nullptr || !Connected()) return false;
		EditMessage message;
		message.Kind = EditFrame::TeamTestRequest;
		message.DisplayName = CleanChatText(name, MAXIMUM_DISPLAY_NAME_BYTES);
		return Client->SendUser(EncodeMessage(message), nowSeconds);
	}

	void EditStream::Grant(EditorId editor, const InstancePath &path, double nowSeconds) {
		if (Server == nullptr) {
			return;
		}

		if (editor == HOST_EDITOR) {
			// The host grants itself by sending what was waiting, with no
			// message in between.
			Flush(path, nowSeconds);
			return;
		}

		for (const auto &member : Members) {
			if (member.first != editor) {
				continue;
			}
			EditMessage granted;
			granted.Kind = EditFrame::Granted;
			granted.Subject = path;
			Server->SendTo(member.second, EncodeMessage(granted), nowSeconds);
			return;
		}
	}

	void EditStream::Flush(const InstancePath &granted, double nowSeconds) {
		// **Oldest first, and only what the grant covers.** An editor's own
		// edits must reach everybody else in the order they were made, whatever
		// order the turns come back in.
		for (size_t index = 0; index < Pending.size();) {
			if (!Contains(granted, Pending[index].Subject) && !Contains(Pending[index].Subject, granted)) {
				index++;
				continue;
			}

			const std::vector<std::byte> payload = Pending[index].Payload;
			const InstancePath subject = Pending[index].Subject;
			Pending.erase(Pending.begin() + static_cast<ptrdiff_t>(index));

			if (Server != nullptr) {
				Broadcast(payload, nowSeconds);
				Tally.Sent++;
				for (const Waiting &woken : Holds.Release(subject, HOST_EDITOR, nowSeconds)) {
					Grant(woken.Holder, woken.Subject, nowSeconds);
				}
				PublishLocks(nowSeconds);
			} else if (Client != nullptr) {
				if (Client->SendUser(payload, nowSeconds)) {
					Tally.Sent++;
				} else {
					Tally.Undelivered++;
				}
			}
		}
	}

	void EditStream::Remember(EditorId editor, engine::replication::ClientId client) {
		for (auto &member : Members) {
			if (member.first == editor) {
				member.second = client;
				return;
			}
		}
		Members.emplace_back(editor, client);
	}

	void EditStream::Forget(engine::replication::ClientId client) {
		std::erase_if(V5Members, [client](const auto &member) { return member.first == client; });
		std::erase_if(V5PendingWelcomes, [client](const auto &member) { return member.Client == client; });
		const auto member = std::find_if(Members.begin(), Members.end(), [client](const auto &held) {
			return held.second == client;
		});
		if (member != Members.end()) {
			const EditorId editor = member->first;
			EditMessage gone;
			gone.Kind = EditFrame::PresenceGone;
			gone.Holder = editor;
			Broadcast(EncodeMessage(gone), PollingAt, client);
			std::erase_if(Presences, [editor](const RemotePresence &presence) {
				return presence.Editor == editor;
			});
			std::erase(PresenceChanged, editor);
			std::erase_if(Batched, [editor](const RemotePresence &held) { return held.Editor == editor; });
			std::erase_if(ChatAllowances, [editor](const ChatAllowance &held) {
				return held.Editor == editor;
			});
			std::erase_if(TestRequests, [editor](const TestRequest &held) { return held.Editor == editor; });
			Members.erase(member);
			for (const Waiting &woken : Holds.ReleaseAll(editor, PollingAt)) {
				Grant(woken.Holder, woken.Subject, PollingAt);
			}
			PublishLocks(PollingAt);
		}
	}

	void EditStream::FlushV5Welcomes(double nowSeconds) {
		if (Server == nullptr) return;
		detail::RetryV5Welcomes(V5PendingWelcomes, nowSeconds, RETRY_SECONDS, [&](const auto &pending) {
			const auto client = pending.Client;
			const auto guest = pending.Guest;
			const auto found = std::find_if(V5Members.begin(), V5Members.end(), [client](const auto &member) {
				return member.first == client;
			});
			const bool fresh = found == V5Members.end();
			if (fresh) V5Members.reserve(V5Members.size() + 1);
			EditMessage welcome;
			welcome.Kind = EditFrame::V5Welcome;
			welcome.GuestSession = guest;
			welcome.HostSession = V5LocalSession;
			if (!Server->SendTo(client, EncodeMessage(welcome), nowSeconds)) return false;
			if (fresh) V5Members.emplace_back(client, guest);
			return true;
		});
	}

	size_t EditStream::Broadcast(
		std::span<const std::byte> payload, double nowSeconds, engine::replication::ClientId except
	) {
		if (Server == nullptr) {
			return 0;
		}

		size_t sent = 0;
		for (const auto &member : Members) {
			if (member.second == except) {
				continue;
			}
			if (Server->SendTo(member.second, payload, nowSeconds)) {
				sent++;
			} else {
				Tally.Undelivered++;
			}
		}
		return sent;
	}

	void EditStream::PublishLocks(double nowSeconds) {
		if (Server == nullptr) {
			return;
		}

		EditMessage message;
		message.Kind = EditFrame::Locks;
		message.Locks.assign(Holds.Held().begin(), Holds.Held().end());
		Broadcast(EncodeMessage(message), nowSeconds);
	}

	void EditStream::Receive(
		std::span<const std::byte> payload, double nowSeconds, engine::replication::ClientId from
	) {
		const std::optional<EditMessage> message = DecodeMessage(payload);
		if (!message) {
			// An editor somebody joined is an editor somebody can send anything
			// to. Counted and dropped.
			Tally.Malformed++;
			return;
		}

		// A guest is numbered by the host, so every editor in the session sees
		// the same number for the same person.
		//
		// **One past the client's slot, because slots start at zero and zero is
		// the host.** Without the offset the first guest to join *is* the host
		// as far as every turn is concerned, and the two take turns with
		// themselves.
		const EditorId sender = Server != nullptr ? from.Index + 1 : HOST_EDITOR;
		const bool knownMember =
			Server == nullptr || std::any_of(Members.begin(), Members.end(), [from](const auto &member) {
				return member.second == from;
			});
		if (Server != nullptr && message->Kind != EditFrame::Hello && !knownMember) {
			Tally.Malformed++;
			return;
		}

		switch (message->Kind) {
		case EditFrame::V5Hello: {
			if (Server == nullptr || !V5Enabled) return;
			const auto found = std::find_if(V5Members.begin(), V5Members.end(), [from](const auto &member) {
				return member.first == from;
			});
			const auto pending =
				std::find_if(V5PendingWelcomes.begin(), V5PendingWelcomes.end(), [from](const auto &member) {
					return member.Client == from;
				});
			if ((found != V5Members.end() && found->second != message->GuestSession) ||
				(pending != V5PendingWelcomes.end() && pending->Guest != message->GuestSession)) {
				Tally.Malformed++;
				return;
			}
			if (pending == V5PendingWelcomes.end())
				V5PendingWelcomes.emplace_back(from, message->GuestSession);
			return;
		}

		case EditFrame::V5Welcome:
			if (Client == nullptr || !V5Enabled || Me == HOST_EDITOR ||
				message->GuestSession != V5LocalSession ||
				(V5HostSession.IsValid() && V5HostSession != message->HostSession)) {
				Tally.Malformed++;
				return;
			}
			V5HostSession = message->HostSession;
			V5Exhausted = false;
			return;

		case EditFrame::Locks:
			// A guest taking the host's picture of whose turn it is. Never
			// consulted to decide anything - a decision two processes could
			// reach differently is a decision that will be.
			Holds.Adopt(message->Locks);
			return;

		case EditFrame::Welcome:
			// Which editor the host is calling this one. Without it a guest
			// could see that somebody has a turn and not whether that somebody
			// is itself.
			Me = message->Holder;
			return;

		case EditFrame::Granted:
			// The turn came round. Everything this editor was holding back for
			// that subtree goes now, oldest first.
			Flush(message->Subject, nowSeconds);
			return;

		case EditFrame::Hello: {
			if (Server == nullptr) {
				// A guest does not arbitrate. A hello arriving at one is a peer
				// that has the roles the wrong way round.
				Tally.Malformed++;
				return;
			}
			if (!knownMember && EditorLimit != 0 && Members.size() + 1 >= EditorLimit) {
				return;
			}

			Remember(sender, from);

			EditMessage welcome;
			welcome.Kind = EditFrame::Welcome;
			welcome.Holder = sender;
			Server->SendTo(from, EncodeMessage(welcome), nowSeconds);

			// And the table as it stands, so a guest joining a session already
			// in progress does not wait for the next change to see who is
			// where.
			EditMessage locks;
			locks.Kind = EditFrame::Locks;
			locks.Locks.assign(Holds.Held().begin(), Holds.Held().end());
			Server->SendTo(from, EncodeMessage(locks), nowSeconds);

			// Every view as it stands, because a view that is not moving is
			// never sent again, and the team test, so somebody joining while
			// one runs can join it too.
			EditMessage views;
			views.Kind = EditFrame::PresenceBatch;
			if (PresenceSent) views.Presences.push_back(*PresenceSent);
			for (const RemotePresence &view : Presences)
				if (view.Editor != sender) views.Presences.push_back(view);
			if (!views.Presences.empty()) Server->SendTo(from, EncodeMessage(views), nowSeconds);

			EditMessage test;
			test.Kind = EditFrame::TeamTest;
			test.Test = Test;
			Server->SendTo(from, EncodeMessage(test), nowSeconds);
			return;
		}

		case EditFrame::Presence: {
			// A guest's view, to the host. Kept and sent on in the next batch.
			if (Server == nullptr) {
				Tally.Malformed++;
				return;
			}
			RemotePresence presence;
			presence.Editor = sender;
			presence.DisplayName = message->DisplayName;
			presence.World = message->PresenceWorld;
			presence.Position = message->PresencePosition;
			presence.Selection = message->PresenceSelection;
			presence.UpdatedAtSeconds = nowSeconds;
			Adopt(std::move(presence));
			if (std::find(PresenceChanged.begin(), PresenceChanged.end(), sender) == PresenceChanged.end())
				PresenceChanged.push_back(sender);
			return;
		}

		case EditFrame::PresenceBatch:
			if (Server != nullptr) {
				Tally.Malformed++;
				return;
			}
			for (RemotePresence view : message->Presences) {
				if (view.Editor == Me) continue;
				if (view.PositionOnly) {
					const auto held = std::find_if(
						Presences.begin(), Presences.end(), [&view](const RemotePresence &known) {
							return known.Editor == view.Editor;
						}
					);
					if (held == Presences.end()) continue;
					held->Position = view.Position;
					held->UpdatedAtSeconds = nowSeconds;
					continue;
				}
				view.UpdatedAtSeconds = nowSeconds;
				Adopt(std::move(view));
			}
			return;

		case EditFrame::Chat: {
			ChatLine line = message->Chat;
			if (Server != nullptr) {
				// **The author is who sent it**, whatever the line claims.
				if (!AllowChat(sender, nowSeconds)) return;
				line.Author = sender;
				EditMessage relay;
				relay.Kind = EditFrame::Chat;
				relay.Chat = line;
				Broadcast(EncodeMessage(relay), nowSeconds, from);
			}
			Remember(std::move(line));
			return;
		}

		case EditFrame::TeamTest:
			if (Server != nullptr) {
				Tally.Malformed++;
				return;
			}
			Test = message->Test;
			return;

		case EditFrame::TeamTestRequest: {
			if (Server == nullptr) {
				Tally.Malformed++;
				return;
			}
			// One entry per editor, so asking twice does not fill the panel.
			const auto found =
				std::find_if(TestRequests.begin(), TestRequests.end(), [sender](const TestRequest &held) {
					return held.Editor == sender;
				});
			if (found != TestRequests.end())
				found->Name = message->DisplayName;
			else
				TestRequests.push_back({sender, message->DisplayName});
			return;
		}

		case EditFrame::PresenceGone:
			if (Server != nullptr) {
				Tally.Malformed++;
				return;
			}
			std::erase_if(Presences, [editor = message->Holder](const RemotePresence &presence) {
				return presence.Editor == editor;
			});
			return;

		case EditFrame::Request: {
			if (Server == nullptr) {
				Tally.Malformed++;
				return;
			}
			Remember(sender, from);

			// **Granted or queued, and never refused for being busy.** Somebody
			// asking for a subtree in use is not somebody doing anything wrong;
			// they are second, and second still gets a turn.
			const Turn turn = Holds.Request(message->Subject, sender, nowSeconds);
			if (turn == Turn::Granted) {
				Grant(sender, message->Subject, nowSeconds);
			}
			PublishLocks(nowSeconds);
			return;
		}

		case EditFrame::Release: {
			if (Server == nullptr) {
				Tally.Malformed++;
				return;
			}
			for (const Waiting &woken : Holds.Release(message->Subject, sender, nowSeconds)) {
				Grant(woken.Holder, woken.Subject, nowSeconds);
			}
			PublishLocks(nowSeconds);
			return;
		}

		case EditFrame::Waypoint:
			break;
		}

		Tally.Received++;
		bool rejected = false;
		Tally.Applied += ApplyEditsChecked(*Log, *Worlds, message->Records, rejected);
		if (rejected)
			ENGINE_WARN("team create: waypoint rejected before replay; peer resynchronization is required");

		// **And then everything of this editor's that has not gone yet, on
		// top.** The waypoint just applied was ordered by the host *before*
		// them; without the replay this machine would sit on a value the host
		// has already superseded while everybody else moved on.
		//
		// A create or an import already put its instances here when it was
		// made, so applying it again would build a second copy for every
		// foreign waypoint that lands while it waits. A created instance is
		// moved to the back of its siblings instead, which is where the host
		// puts it, so a path naming the first of two same-named siblings means
		// the same instance everywhere. Everything else is applied again.
		for (const Held &waiting : Pending) {
			if (rejected || !Overlaps(waiting.Subject, CommonRoot(message->Records))) continue;
			for (const auto &[world, id] : waiting.Created) {
				const Entity created = Log->Resolve(id);
				if (created == NULL_ENTITY) continue;
				Worlds->Enter(world, [&](Store &store) {
					if (!store.Alive(created)) return;
					const Entity parent = store.ParentOf(created);
					if (parent == NULL_ENTITY) return;
					store.SetParent(created, NULL_ENTITY);
					store.SetParent(created, parent);
				});
			}
			std::vector<EditRecord> restated;
			for (const EditRecord &record : waiting.Records)
				if (record.Kind != CommandKind::Create && record.Kind != CommandKind::UiDocumentImport)
					restated.push_back(record);
			if (!restated.empty()) ApplyEdits(*Log, *Worlds, restated);
		}

		if (Server != nullptr) {
			// **The relay, and the exception is the point.** Everybody else
			// hears it in the order this process applied it, which is what
			// makes a path resolve to the same instance in every editor;
			// sending it back to its author would have them apply their own
			// change twice.
			if (!rejected) {
				Broadcast(payload, nowSeconds, from);
				Tally.Relayed++;
			}

			// Release the turn even on rejection so the next editor can proceed.
			const InstancePath root = CommonRoot(message->Records);
			for (const Waiting &woken : Holds.Release(root, sender, nowSeconds)) {
				Grant(woken.Holder, woken.Subject, nowSeconds);
			}
			PublishLocks(nowSeconds);
		}
	}

	void EditStream::Pump(double nowSeconds) {
		PollingAt = nowSeconds;

		if (Server != nullptr) {
			// A grant whose guard has fired holds nobody up whether or not
			// anybody sweeps it - but sweeping is what hands the turn to
			// whoever was waiting behind an editor that died.
			const std::vector<Waiting> woken = Holds.Expire(nowSeconds);
			for (const Waiting &next : woken) {
				Grant(next.Holder, next.Subject, nowSeconds);
			}
			if (!woken.empty()) {
				PublishLocks(nowSeconds);
			}
		}

		// A grant that never arrived is asked for again rather than waited on
		// for ever. One lost datagram must not strand an edit.
		if (Client != nullptr && Client->Admitted()) {
			for (Held &held : Pending) {
				if (nowSeconds - held.AskedAtSeconds < RETRY_SECONDS) {
					continue;
				}
				EditMessage request;
				request.Kind = EditFrame::Request;
				request.Subject = held.Subject;
				if (Client->SendUser(EncodeMessage(request), nowSeconds)) {
					held.AskedAtSeconds = nowSeconds;
				}
			}
		}

		if (Server != nullptr) {
			Server->Poll(nowSeconds);
			// **Before the advance, and it is not optional.** A listener's only
			// other flush is inside `Publish`, which this session never calls:
			// there is no world here, the document is the thing being shared
			// and it is shared as edits. Without this the host's
			// acknowledgements never leave, every guest's reliable window
			// fills, and a link that is working perfectly gives up.
			Server->Flush(nowSeconds);
			FlushPresences(nowSeconds);
			Server->Advance(nowSeconds);
			FlushV5Welcomes(nowSeconds);
			return;
		}
		if (Client != nullptr) {
			Client->Poll(*Unused, nowSeconds);

			// Once, when the link comes up. A guest that never says hello never
			// learns its own number, and would grey out its own work.
			if (!Greeted && Client->Admitted()) {
				EditMessage hello;
				hello.Kind = EditFrame::Hello;
				Greeted = Client->SendUser(EncodeMessage(hello), nowSeconds);
			}
			if (V5Enabled && Connected() && !V5HostSession.IsValid() && !V5Exhausted &&
				(V5LastHelloAt < 0.0 || nowSeconds - V5LastHelloAt >= RETRY_SECONDS)) {
				if (V5HelloAttempts >= 3) {
					V5Exhausted = true;
				} else {
					EditMessage hello;
					hello.Kind = EditFrame::V5Hello;
					hello.GuestSession = V5LocalSession;
					if (Client->SendUser(EncodeMessage(hello), nowSeconds)) ++V5HelloAttempts;
				}
				V5LastHelloAt = nowSeconds;
			}

			Client->Advance(nowSeconds);

			if (!Client->Live()) {
				// **A view is true only while the session that supplied it exists.**
				// `Admitted` deliberately remains historical in `Connector`, so it
				// cannot decide whether the name and selection we last saw are still
				// somebody at the other end. Dropping them here removes stale arrows
				// and selection boxes while a reconnect starts with a fresh welcome.
				Me = HOST_EDITOR;
				Greeted = false;
				V5HostSession = {};
				V5LastHelloAt = -1.0;
				V5HelloAttempts = 0;
				V5Exhausted = false;
				Presences.clear();
				PresenceSent.reset();
				// A test the host can no longer tell us about is one this
				// editor must not keep a client in.
				Test = {};
				Holds.Adopt({});
			}
		}
	}
}

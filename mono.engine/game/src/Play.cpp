#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Play.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/script/PortalObservation.hpp>
#include <engine/script/PortalTransfer.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <system_error>

namespace engine::game {

	namespace {
		bool ValidPlayerMotion(const PlayerMotion &sample) {
			return sample.Player != ecs::NULL_ENTITY && sample.Root != ecs::NULL_ENTITY &&
				   sample.Player != sample.Root && sample.Motion.InputTick != 0 &&
				   script::ValidPortalTransferMotion(sample.Motion);
		}
		// A tag, three floats, a flag, the input step duration, three facing
		// floats, the possession revision, and the edits: their flags and a height. Stated as a constant
		// because `DecodeMoveInput` refuses anything else - see the header for why the length and not the tag
		// alone is what separates this from a shot.
		constexpr size_t MOVE_BYTES = 1 + 3 * sizeof(float) + 1 + sizeof(double) + 3 * sizeof(float) +
									  sizeof(uint32_t) + 1 + sizeof(float);
		// The bits of a move's edit flags.
		constexpr uint8_t EDITS_HIP_HEIGHT = 1, EDITS_PLATFORM_STAND = 2, PLATFORM_STANDS = 4;

		// The same, then the sender's followed crossing: a serial and a rotation.
		constexpr size_t MOVE_TRANSIT_BYTES = MOVE_BYTES + sizeof(uint64_t) + 4 * sizeof(float);

		constexpr size_t MAXIMUM_TELEPORT_DATA_BYTES = 64u * 1024u;
		constexpr size_t MAXIMUM_TELEPORT_MESSAGE_BYTES = 1024;

		bool ValidTeleportRequest(const TeleportRequest &request) {
			return request.Id != 0 && !request.Place.empty() &&
				   request.Place.size() <= script::MAXIMUM_TELEPORT_NAME_BYTES &&
				   request.Data.size() <= MAXIMUM_TELEPORT_DATA_BYTES &&
				   request.Spawn.size() <= script::MAXIMUM_TELEPORT_NAME_BYTES &&
				   request.Instance.size() <= script::MAXIMUM_TELEPORT_NAME_BYTES;
		}

		bool ValidTeleportResult(const TeleportRequestResult &result) {
			return result.Id != 0 && result.Message.size() <= MAXIMUM_TELEPORT_MESSAGE_BYTES &&
				   static_cast<uint8_t>(result.Decision) <=
					   static_cast<uint8_t>(TeleportRequestDecision::Processed);
		}

		std::vector<std::byte> FinishedBytes(const core::ByteWriter &writer) {
			const std::span<const std::byte> bytes = writer.Bytes();
			return {bytes.begin(), bytes.end()};
		}
	}

	std::vector<std::byte> EncodeJoinNotice(const JoinNotice &notice) {
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::AssignPlayer));
		writer.WriteUInt64(notice.Player.Id);
		return FinishedBytes(writer);
	}

	bool DecodeJoinNotice(std::span<const std::byte> message, JoinNotice &out) {
		core::ByteReader reader(message);

		const uint8_t tag = reader.ReadUInt8();
		if (reader.Failed() || tag != static_cast<uint8_t>(PlayMessage::AssignPlayer)) {
			return false;
		}

		const uint64_t id = reader.ReadUInt64();
		if (reader.Failed()) {
			return false;
		}

		out.Player = ecs::Entity(id);
		return true;
	}

	MoveInput ReadLocalMove(const ecs::Store &store, ecs::Entity player) {
		MoveInput move;
		move.StepSeconds = store.Time().Delta;
		move.PossessionRevision = scene::PossessionRevisionOf(store, player);
		move.Jump = scene::LocalJumpWanted(store);
		const auto *intent = store.Resource<scene::LocalMoveIntent>();
		if (intent == nullptr) return move;
		move.Direction = intent->Direction;
		move.FacingDirection = intent->Facing;
		if (const auto *edits = scene::LocalEditsOf(store, scene::LocalActiveHumanoid(store))) {
			move.HipHeight = edits->HipHeight;
			move.EditsHipHeight = edits->EditsHipHeight;
			move.EditsPlatformStand = edits->EditsPlatformStand;
			move.PlatformStand = edits->PlatformStand;
		}
		if (intent->HasTransit) {
			const glm::quat seen = intent->TransitFrame.Rotation();
			move.HasTransit = true;
			move.TransitSerial = intent->TransitSerial;
			move.TransitRotation[0] = seen.x;
			move.TransitRotation[1] = seen.y;
			move.TransitRotation[2] = seen.z;
			move.TransitRotation[3] = seen.w;
		}
		return move;
	}

	std::vector<std::byte> EncodeMoveInput(const MoveInput &input) {
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::Move));
		writer.WriteFloat(input.Direction.X);
		writer.WriteFloat(input.Direction.Y);
		writer.WriteFloat(input.Direction.Z);
		writer.WriteUInt8(input.Jump ? 1 : 0);
		writer.WriteDouble(input.StepSeconds);
		writer.WriteFloat(input.FacingDirection.X);
		writer.WriteFloat(input.FacingDirection.Y);
		writer.WriteFloat(input.FacingDirection.Z);
		writer.WriteUInt32(input.PossessionRevision);
		writer.WriteUInt8(
			static_cast<uint8_t>(
				(input.EditsHipHeight ? EDITS_HIP_HEIGHT : 0) |
				(input.EditsPlatformStand ? EDITS_PLATFORM_STAND : 0) |
				(input.PlatformStand ? PLATFORM_STANDS : 0)
			)
		);
		writer.WriteFloat(input.HipHeight);
		if (input.HasTransit) {
			writer.WriteUInt64(input.TransitSerial);
			for (const float lane : input.TransitRotation)
				writer.WriteFloat(lane);
		}
		return FinishedBytes(writer);
	}

	bool DecodeMoveInput(std::span<const std::byte> bytes, MoveInput &out) {
		if (bytes.size() != MOVE_BYTES && bytes.size() != MOVE_TRANSIT_BYTES) {
			return false;
		}

		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::Move)) {
			return false;
		}

		MoveInput input;
		input.Direction.X = reader.ReadFloat();
		input.Direction.Y = reader.ReadFloat();
		input.Direction.Z = reader.ReadFloat();
		input.Jump = reader.ReadUInt8() != 0;
		input.StepSeconds = reader.ReadDouble();
		input.FacingDirection.X = reader.ReadFloat();
		input.FacingDirection.Y = reader.ReadFloat();
		input.FacingDirection.Z = reader.ReadFloat();
		input.PossessionRevision = reader.ReadUInt32();
		const uint8_t edits = reader.ReadUInt8();
		input.EditsHipHeight = (edits & EDITS_HIP_HEIGHT) != 0;
		input.EditsPlatformStand = (edits & EDITS_PLATFORM_STAND) != 0;
		input.PlatformStand = (edits & PLATFORM_STANDS) != 0;
		input.HipHeight = reader.ReadFloat();
		if (bytes.size() == MOVE_TRANSIT_BYTES) {
			input.HasTransit = true;
			input.TransitSerial = reader.ReadUInt64();
			for (float &lane : input.TransitRotation)
				lane = reader.ReadFloat();
		}

		if (reader.Failed()) {
			return false;
		}

		// **A NaN would poison the character's transform for the rest of the
		// run**, and it costs one client one packet to send. Every value that
		// arrives from a peer is checked here rather than where it is used,
		// because there is one decoder and several readers.
		if (!std::isfinite(input.Direction.X) || !std::isfinite(input.Direction.Y) ||
			!std::isfinite(input.Direction.Z) || !std::isfinite(input.StepSeconds) || input.StepSeconds < 0 ||
			!std::isfinite(input.FacingDirection.X) || !std::isfinite(input.FacingDirection.Y) ||
			!std::isfinite(input.FacingDirection.Z) || !std::isfinite(input.HipHeight)) {
			return false;
		}
		input.StepSeconds = std::min(input.StepSeconds, script::MAXIMUM_PLAYER_INPUT_STEP);
		input.HipHeight = std::clamp(input.HipHeight, 0.0f, scene::MAXIMUM_HIP_HEIGHT);
		if (input.HasTransit) {
			float length = 0.0f;
			for (const float lane : input.TransitRotation) {
				if (!std::isfinite(lane)) return false;
				length += lane * lane;
			}
			if (!(length > 0.5f && length < 1.5f)) return false;
		}

		// **Normalised by the host and never by the sender.** A client that
		// sent a direction of length ten would otherwise walk ten times as
		// fast, which is the oldest cheat there is.
		const float length = input.Direction.Magnitude();
		input.Direction = length > 0.0f ? input.Direction * (1.0f / length) : core::Vector3{};
		const float facing = input.FacingDirection.Magnitude();
		input.FacingDirection = facing > 0.0f ? input.FacingDirection * (1.0f / facing) : core::Vector3{};
		out = input;
		return true;
	}

	std::vector<std::byte> EncodePlayerMotion(const PlayerMotion &sample) {
		if (!ValidPlayerMotion(sample)) return {};
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::PlayerMotion));
		writer.WriteUInt64(sample.Player.Id);
		writer.WriteUInt64(sample.Root.Id);
		if (!script::WritePortalTransferMotion(writer, sample.Motion)) return {};
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	bool DecodePlayerMotion(std::span<const std::byte> bytes, PlayerMotion &out) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::PlayerMotion)) return false;
		PlayerMotion sample;
		sample.Player = ecs::Entity(reader.ReadUInt64());
		sample.Root = ecs::Entity(reader.ReadUInt64());
		if (!script::ReadPortalTransferMotion(reader, sample.Motion) || reader.Remaining() != 0 ||
			!ValidPlayerMotion(sample))
			return false;
		out = sample;
		return true;
	}

	std::optional<PlayerMotion>
	CapturePlayerMotion(const ecs::Store &store, ecs::Entity player, uint64_t consumedInput) {
		if (store.AdoptOnly() || consumedInput == 0) return {};
		if (const auto applied = script::AppliedPortalPlayerInput(store, player)) consumedInput = *applied;
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
		if (!rig) return {};
		const auto *root = store.Get<scene::Transform>(rig->Root);
		const auto *humanoid = store.Get<scene::Humanoid>(rig->Humanoid);
		if (!root || !humanoid) return {};
		// A sleeping body carries no `scene::Motion`: it is at rest. A player
		// standing still still needs its pose acknowledged, or the client's
		// unconfirmed input grows for as long as it waits.
		const auto *velocity = store.Get<scene::Motion>(rig->Root);
		const scene::Motion resting;
		if (!velocity) velocity = &resting;
		PlayerMotion sample{
			player,
			rig->Root,
			{script::PortalTransferIncarnation(store),
			 store.Time().Tick,
			 consumedInput,
			 root->Frame,
			 velocity->Linear,
			 velocity->Angular,
			 humanoid->WalkSpeed,
			 humanoid->JumpSpeed,
			 humanoid->Grounded,
			 store.Time().Elapsed}
		};
		if (!ValidPlayerMotion(sample)) return {};
		return sample;
	}

	bool ApplyMoveInput(ecs::Store &store, ecs::Entity player, const MoveInput &move, uint64_t inputTick) {
		const bool forwarded = script::ForwardPortalPlayerMove(
			store, player, move.Direction, move.Jump, inputTick, move.StepSeconds
		);
		const ecs::Entity character = scene::CharacterOf(store, player);

		const auto *rig = store.Get<scene::Character>(character);
		if (rig == nullptr) {
			return forwarded;
		}

		if (!store.Has<scene::Humanoid>(rig->Humanoid)) {
			return forwarded;
		}

		// Read against a body the player no longer possesses.
		if (move.PossessionRevision != scene::PossessionRevisionOf(store, player)) {
			return forwarded;
		}

		// A player decides these two for its own character, as on Roblox.
		if (move.EditsHipHeight && store.Get<scene::Humanoid>(rig->Humanoid)->HipHeight != move.HipHeight)
			store.GetMutableImmediate<scene::Humanoid>(rig->Humanoid)->HipHeight = move.HipHeight;
		if (move.EditsPlatformStand &&
			store.Get<scene::Humanoid>(rig->Humanoid)->PlatformStand != move.PlatformStand)
			(void)scene::SetPlatformStand(store, rig->Humanoid, move.PlatformStand);

		const auto disposition = script::SchedulePortalPlayerMove(
			store, player, move.Direction, move.Jump, inputTick, move.StepSeconds
		);
		if (disposition != script::PortalInputDisposition::Immediate)
			return disposition == script::PortalInputDisposition::Queued;
		script::ClosePortalPlayerMoveForwarding(store, player, inputTick);
		const core::Vector3 previousDirection = scene::CommandOf(store, rig->Humanoid).Move;
		core::Vector3 direction = move.Direction;
		core::Vector3 facing = move.FacingDirection;
		// Turn a direction read before the sender's view followed the latest
		// crossing by the crossings it has not seen, as the camera script turns
		// that view when they arrive.
		if (move.HasTransit && (move.Direction != core::Vector3{} || move.FacingDirection != core::Vector3{}))
			if (const auto *went = store.Get<scene::PortalTransit>(rig->Root);
				went != nullptr && went->Serial > move.TransitSerial) {
				const glm::quat seen = glm::normalize(
					glm::quat(
						move.TransitRotation[3],
						move.TransitRotation[0],
						move.TransitRotation[1],
						move.TransitRotation[2]
					)
				);
				const glm::quat unseen = glm::normalize(went->Frame.Rotation() * glm::conjugate(seen));
				const glm::vec3 turned =
					unseen * glm::vec3(move.Direction.X, move.Direction.Y, move.Direction.Z);
				const glm::vec3 faced =
					unseen *
					glm::vec3(move.FacingDirection.X, move.FacingDirection.Y, move.FacingDirection.Z);
				direction = core::Vector3{turned.x, turned.y, turned.z};
				facing = core::Vector3{faced.x, faced.y, faced.z};
			}
		const uint32_t lease = scene::PlayerDriverOf(store, rig->Humanoid, player);
		if (!scene::WriteIntent(store, rig->Humanoid, lease, direction, move.Jump, facing)) {
			return forwarded;
		}
		if (forwarded) script::NotePortalPlayerInputApplied(store, player, inputTick);
		script::ObservePortalNativeInput(store, player, inputTick, move.Direction);
		if (previousDirection != core::Vector3{} && direction == core::Vector3{}) {
			ENGINE_LOG(
				core::LogLevel::Trace,
				"portal-input-stop",
				"route=native incarnation={} player={} humanoid={} world_tick={} input_tick={} "
				"direction=0,0,0",
				script::PortalTransferIncarnation(store),
				player.Id,
				rig->Humanoid.Id,
				store.Time().Tick,
				inputTick
			);
		}
		static const core::LogCategory controlTrace("portal-input");
		if (controlTrace.Enabled(core::LogLevel::Trace)) {
			const auto *root = store.Get<scene::Transform>(rig->Root);
			ENGINE_LOG(
				core::LogLevel::Trace,
				"portal-input",
				"route=native incarnation={} player={} world_tick={} input_tick={} delta={} input_step={} "
				"direction={},{},{} position={},{},{} humanoid={} applied_direction={},{},{}",
				script::PortalTransferIncarnation(store),
				player.Id,
				store.Time().Tick,
				inputTick,
				store.Time().Delta,
				move.StepSeconds,
				move.Direction.X,
				move.Direction.Y,
				move.Direction.Z,
				root ? root->Frame.Position.X : 0,
				root ? root->Frame.Position.Y : 0,
				root ? root->Frame.Position.Z : 0,
				rig->Humanoid.Id,
				direction.X,
				direction.Y,
				direction.Z
			);
		}
		return true;
	}

	std::vector<std::byte> EncodeTeleportRequest(const TeleportRequest &request) {
		if (!ValidTeleportRequest(request)) {
			return {};
		}

		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::TeleportRequest));
		writer.WriteUInt64(request.Id);
		writer.WriteString(request.Place);
		const uint32_t dataBytes = static_cast<uint32_t>(request.Data.size());
		writer.WriteUInt32(dataBytes);
		writer.WriteRaw(request.Data.data(), request.Data.size());
		writer.WriteString(request.Spawn);
		writer.WriteString(request.Instance);
		return FinishedBytes(writer);
	}

	bool DecodeTeleportRequest(std::span<const std::byte> bytes, TeleportRequest &out) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::TeleportRequest)) {
			return false;
		}

		TeleportRequest request;
		request.Id = reader.ReadUInt64();
		const std::string_view place = reader.ReadString();
		const uint32_t dataBytes = reader.ReadUInt32();
		if (reader.Failed() || request.Id == 0 || place.empty() ||
			place.size() > script::MAXIMUM_TELEPORT_NAME_BYTES || dataBytes > MAXIMUM_TELEPORT_DATA_BYTES) {
			return false;
		}

		request.Place = place;
		request.Data.resize(dataBytes);
		if (dataBytes != 0 && !reader.ReadRaw(request.Data.data(), dataBytes)) {
			return false;
		}
		const std::string_view spawn = reader.ReadString();
		if (reader.Failed() || spawn.size() > script::MAXIMUM_TELEPORT_NAME_BYTES) {
			return false;
		}
		request.Spawn = spawn;
		const std::string_view instance = reader.ReadString();
		if (reader.Failed() || instance.size() > script::MAXIMUM_TELEPORT_NAME_BYTES || !reader.AtEnd()) {
			return false;
		}
		request.Instance = instance;

		out = std::move(request);
		return true;
	}

	std::vector<std::byte> EncodeTeleportResult(const TeleportRequestResult &result) {
		if (!ValidTeleportResult(result)) {
			return {};
		}

		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::TeleportResult));
		writer.WriteUInt64(result.Id);
		writer.WriteUInt8(static_cast<uint8_t>(result.Decision));
		writer.WriteString(result.Message);
		return FinishedBytes(writer);
	}

	bool DecodeTeleportResult(std::span<const std::byte> bytes, TeleportRequestResult &out) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::TeleportResult)) {
			return false;
		}

		TeleportRequestResult result;
		result.Id = reader.ReadUInt64();
		const uint8_t decision = reader.ReadUInt8();
		const std::string_view message = reader.ReadString();
		if (reader.Failed() || result.Id == 0 || message.size() > MAXIMUM_TELEPORT_MESSAGE_BYTES ||
			decision > static_cast<uint8_t>(TeleportRequestDecision::Processed) || !reader.AtEnd()) {
			return false;
		}

		result.Decision = static_cast<TeleportRequestDecision>(decision);
		result.Message = message;
		out = std::move(result);
		return true;
	}

	namespace {
		bool KnownOutcome(uint8_t outcome) {
			return outcome < script::TELEPORT_OUTCOME_COUNT;
		}

		bool ValidToken(std::string_view token) {
			return token.size() == 64 && std::all_of(token.begin(), token.end(), [](char digit) {
					   return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f');
				   });
		}

		// The longest IPv6 text, with every group written and an IPv4 tail.
		constexpr size_t MAXIMUM_ADDRESS_BYTES = 45;

		bool ValidIPv4(std::string_view text) {
			size_t octets = 0;
			while (true) {
				const size_t dot = text.find('.');
				const std::string_view octet = text.substr(0, dot);
				// A leading zero is refused because some parsers read it as octal.
				if (octet.empty() || octet.size() > 3 || (octet.size() > 1 && octet.front() == '0'))
					return false;
				unsigned value = 0;
				const auto parsed = std::from_chars(octet.data(), octet.data() + octet.size(), value);
				if (parsed.ec != std::errc{} || parsed.ptr != octet.data() + octet.size() || value > 255)
					return false;
				++octets;
				if (dot == std::string_view::npos) return octets == 4;
				text.remove_prefix(dot + 1);
			}
		}

		// Counts the 16-bit groups in one side of an IPv6 address, or nothing when
		// it is malformed. Only the last groups of the address may be an IPv4 tail.
		std::optional<size_t> IPv6Groups(std::string_view text, bool last) {
			if (text.empty()) return 0;
			size_t groups = 0;
			while (true) {
				const size_t colon = text.find(':');
				const std::string_view group = text.substr(0, colon);
				if (last && colon == std::string_view::npos && group.find('.') != std::string_view::npos)
					return ValidIPv4(group) ? std::optional(groups + 2) : std::nullopt;
				unsigned value = 0;
				const auto parsed = std::from_chars(group.data(), group.data() + group.size(), value, 16);
				if (group.empty() || group.size() > 4 || parsed.ec != std::errc{} ||
					parsed.ptr != group.data() + group.size())
					return std::nullopt;
				++groups;
				if (colon == std::string_view::npos) return groups;
				text.remove_prefix(colon + 1);
			}
		}
	}

	// Written out rather than asked of `net`, which this module does not link:
	// nothing here opens a socket.
	bool IsNumericAddress(std::string_view text) {
		if (text.size() > MAXIMUM_ADDRESS_BYTES) return false;
		if (text.find(':') == std::string_view::npos) return ValidIPv4(text);
		const size_t gap = text.find("::");
		if (gap == std::string_view::npos) return IPv6Groups(text, true) == size_t{8};
		const auto before = IPv6Groups(text.substr(0, gap), false);
		const auto after = IPv6Groups(text.substr(gap + 2), true);
		// The gap stands for at least one group.
		return before && after && *before + *after <= 7;
	}

	std::vector<std::byte> EncodeTeleportHandoff(const TeleportHandoff &handoff) {
		const bool route = handoff.Refusal.empty();
		if (!ValidToken(handoff.Token) || (route && (handoff.Port == 0 || handoff.Identity.IsZero())) ||
			(!handoff.Address.empty() && !IsNumericAddress(handoff.Address)) ||
			handoff.Refusal.size() > MAXIMUM_TELEPORT_MESSAGE_BYTES ||
			route != (handoff.Outcome == script::TeleportOutcome::Success) ||
			!KnownOutcome(static_cast<uint8_t>(handoff.Outcome)) || handoff.Place.empty() ||
			handoff.Place.size() > script::MAXIMUM_TELEPORT_NAME_BYTES)
			return {};
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::TeleportHandoff));
		writer.WriteString(handoff.Place);
		writer.WriteString(handoff.Token);
		writer.WriteUInt16(handoff.Port);
		writer.WriteString(handoff.Address);
		writer.WriteRaw(handoff.Identity.Value.data(), handoff.Identity.Value.size());
		writer.WriteString(handoff.Refusal);
		writer.WriteUInt8(static_cast<uint8_t>(handoff.Outcome));
		return FinishedBytes(writer);
	}

	bool DecodeTeleportHandoff(std::span<const std::byte> bytes, TeleportHandoff &out) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::TeleportHandoff)) return false;
		TeleportHandoff handoff;
		const std::string_view place = reader.ReadString();
		if (reader.Failed() || place.empty() || place.size() > script::MAXIMUM_TELEPORT_NAME_BYTES)
			return false;
		handoff.Place = place;
		const std::string_view token = reader.ReadString();
		if (reader.Failed() || !ValidToken(token)) return false;
		handoff.Token = token;
		handoff.Port = reader.ReadUInt16();
		const std::string_view address = reader.ReadString();
		if (reader.Failed() || (!address.empty() && !IsNumericAddress(address))) return false;
		handoff.Address = address;
		if (!reader.ReadRaw(handoff.Identity.Value.data(), handoff.Identity.Value.size())) return false;
		const std::string_view refusal = reader.ReadString();
		if (reader.Failed() || refusal.size() > MAXIMUM_TELEPORT_MESSAGE_BYTES) return false;
		handoff.Refusal = refusal;
		const uint8_t outcome = reader.ReadUInt8();
		if (reader.Failed() || !reader.AtEnd() || !KnownOutcome(outcome)) return false;
		handoff.Outcome = static_cast<script::TeleportOutcome>(outcome);
		if (handoff.Refusal.empty() != (handoff.Outcome == script::TeleportOutcome::Success)) return false;
		if (handoff.Refusal.empty() && (handoff.Port == 0 || handoff.Identity.IsZero())) return false;
		out = std::move(handoff);
		return true;
	}

	std::vector<std::byte> EncodeTeleportClaim(const TeleportClaim &claim) {
		if (!ValidToken(claim.Token)) return {};
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::TeleportClaim));
		writer.WriteString(claim.Token);
		return FinishedBytes(writer);
	}

	bool DecodeTeleportClaim(std::span<const std::byte> bytes, TeleportClaim &out) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::TeleportClaim)) return false;
		const std::string_view token = reader.ReadString();
		if (reader.Failed() || !reader.AtEnd() || !ValidToken(token)) return false;
		out.Token = token;
		return true;
	}

	std::vector<std::byte> EncodeTeleportNotice(const script::TeleportNotice &notice) {
		const auto state = static_cast<uint8_t>(notice.State);
		const auto outcome = static_cast<uint8_t>(notice.Outcome);
		if (state >= script::TELEPORT_STATE_COUNT || !KnownOutcome(outcome) || notice.Place.empty() ||
			notice.Place.size() > script::MAXIMUM_TELEPORT_NAME_BYTES ||
			notice.Spawn.size() > script::MAXIMUM_TELEPORT_NAME_BYTES ||
			notice.Message.size() > MAXIMUM_TELEPORT_MESSAGE_BYTES)
			return {};
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::TeleportNotice));
		writer.WriteUInt8(state);
		writer.WriteUInt8(outcome);
		writer.WriteString(notice.Place);
		writer.WriteString(notice.Spawn);
		writer.WriteString(notice.Message);
		return FinishedBytes(writer);
	}

	bool DecodeTeleportNotice(std::span<const std::byte> bytes, script::TeleportNotice &out) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::TeleportNotice)) return false;
		const uint8_t state = reader.ReadUInt8();
		const uint8_t outcome = reader.ReadUInt8();
		if (reader.Failed() || state >= script::TELEPORT_STATE_COUNT || !KnownOutcome(outcome)) return false;
		script::TeleportNotice notice;
		notice.State = static_cast<script::TeleportState>(state);
		notice.Outcome = static_cast<script::TeleportOutcome>(outcome);
		const std::string_view place = reader.ReadString();
		if (reader.Failed() || place.empty() || place.size() > script::MAXIMUM_TELEPORT_NAME_BYTES)
			return false;
		notice.Place = place;
		const std::string_view spawn = reader.ReadString();
		if (reader.Failed() || spawn.size() > script::MAXIMUM_TELEPORT_NAME_BYTES) return false;
		notice.Spawn = spawn;
		const std::string_view message = reader.ReadString();
		if (reader.Failed() || !reader.AtEnd() || message.size() > MAXIMUM_TELEPORT_MESSAGE_BYTES)
			return false;
		notice.Message = message;
		out = std::move(notice);
		return true;
	}
}

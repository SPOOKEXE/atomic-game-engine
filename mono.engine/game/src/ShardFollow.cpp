#include <engine/core/Bytes.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/ShardFollow.hpp>

#include <algorithm>
#include <utility>

namespace engine::game {

	namespace {
		constexpr size_t MAXIMUM_SHARD_NAME = 256;
		constexpr size_t MAXIMUM_HOST_ADDRESS = 64;

		struct Parts {
			bool Token = false;
			bool Route = false;
			bool Player = false;
		};

		Parts PartsOf(ShardFollowKind kind) {
			switch (kind) {
			case ShardFollowKind::Route:
				return {.Token = true, .Route = true};
			case ShardFollowKind::Ready:
			case ShardFollowKind::Crossed:
			case ShardFollowKind::Claim:
			case ShardFollowKind::Refused:
				return {.Token = true};
			case ShardFollowKind::Claimed:
				return {.Token = true, .Player = true};
			case ShardFollowKind::Ask:
			case ShardFollowKind::Standby:
				break;
			}
			return {};
		}

		bool Valid(const ShardFollowMessage &message) {
			const Parts parts = PartsOf(message.Kind);
			if (message.World.empty() || message.World.size() > MAXIMUM_SHARD_NAME ||
				message.World.find('\0') != std::string::npos)
				return false;
			// An answer between hosts has no secret in it. The host adds one.
			const bool named =
				std::ranges::any_of(message.Token, [](std::byte byte) { return byte != std::byte{}; });
			if (parts.Token && !named && message.Kind != ShardFollowKind::Route) return false;
			if (parts.Route && (message.Port == 0 || message.Identity.IsZero() ||
								message.Address.size() > MAXIMUM_HOST_ADDRESS ||
								(!message.Address.empty() && !IsNumericAddress(message.Address))))
				return false;
			return !parts.Player || message.Player != ecs::NULL_ENTITY;
		}
	}

	std::vector<std::byte> EncodeShardFollow(const ShardFollowMessage &message) {
		if (!Valid(message)) return {};
		const Parts parts = PartsOf(message.Kind);
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::ShardFollow));
		writer.WriteUInt8(static_cast<uint8_t>(message.Kind));
		writer.WriteString(message.World);
		if (parts.Token) writer.WriteRaw(message.Token.data(), message.Token.size());
		if (parts.Route) {
			writer.WriteUInt16(message.Port);
			writer.WriteString(message.Address);
			writer.WriteRaw(message.Identity.Value.data(), message.Identity.Value.size());
		}
		if (parts.Player) {
			writer.WriteUInt64(message.Player.Id);
			writer.WriteUInt64(message.InputThrough);
		}
		return writer.TakeBytes();
	}

	bool DecodeShardFollow(std::span<const std::byte> bytes, ShardFollowMessage &out) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::ShardFollow)) return false;
		const uint8_t kind = reader.ReadUInt8();
		if (reader.Failed() || kind > static_cast<uint8_t>(ShardFollowKind::Refused)) return false;
		ShardFollowMessage message;
		message.Kind = static_cast<ShardFollowKind>(kind);
		const Parts parts = PartsOf(message.Kind);
		message.World = std::string(reader.ReadString());
		if (parts.Token) (void)reader.ReadRaw(message.Token.data(), message.Token.size());
		if (parts.Route) {
			message.Port = reader.ReadUInt16();
			message.Address = std::string(reader.ReadString());
			(void)reader.ReadRaw(message.Identity.Value.data(), message.Identity.Value.size());
		}
		if (parts.Player) {
			message.Player = ecs::Entity{reader.ReadUInt64()};
			message.InputThrough = reader.ReadUInt64();
		}
		if (reader.Failed() || !reader.AtEnd() || !Valid(message)) return false;
		out = std::move(message);
		return true;
	}

	ShardFollower::Near *ShardFollower::Find(std::string_view world) {
		const auto found =
			std::ranges::find_if(Known, [&](const Near &near) { return near.Route.World == world; });
		return found == Known.end() ? nullptr : &*found;
	}

	bool ShardFollower::Hear(std::span<const std::byte> bytes, double nowSeconds) {
		ShardFollowMessage message;
		if (!DecodeShardFollow(bytes, message)) return false;
		Near *near = Find(message.World);
		if (message.Kind == ShardFollowKind::Crossed) {
			// Without a way there nothing is claimed, and it is overdue in the end.
			CrossedTo = message.World;
			CrossedAt = nowSeconds;
			if (near == nullptr) return true;
			near->Route.Token = message.Token;
			return true;
		}
		if (message.Kind != ShardFollowKind::Route || !CrossedTo.empty()) return true;
		if (near == nullptr) {
			if (Known.size() >= MAXIMUM_ROUTES) return true;
			near = &Known.emplace_back();
		} else if (near->Route != message) {
			// It runs somewhere else now, so the connection to it is of no use.
			near->Told = false;
		}
		near->Route = std::move(message);
		near->HeardAt = nowSeconds;
		near->Owed = true;
		return true;
	}

	bool ShardFollower::HostLost(double nowSeconds) {
		if (!CrossedTo.empty()) return true;
		const auto told = std::ranges::find_if(Known, [](const Near &near) { return near.Told; });
		if (told == Known.end()) return false;
		CrossedTo = told->Route.World;
		CrossedAt = nowSeconds;
		return true;
	}

	const std::vector<ShardFollower::Near> &ShardFollower::Shards(double nowSeconds) {
		// What was told while crossing stays, since nobody repeats it any more.
		if (CrossedTo.empty())
			std::erase_if(Known, [&](const Near &near) {
				return nowSeconds - near.HeardAt >= SHARD_STANDBY_SECONDS;
			});
		return Known;
	}

	std::vector<std::byte> ShardFollower::ReadyFor(std::string_view world) const {
		const auto near =
			std::ranges::find_if(Known, [&](const Near &each) { return each.Route.World == world; });
		if (near == Known.end() || !near->Owed) return {};
		ShardFollowMessage message = near->Route;
		message.Kind = ShardFollowKind::Ready;
		return EncodeShardFollow(message);
	}

	void ShardFollower::MarkTold(std::string_view world) {
		if (Near *near = Find(world)) {
			near->Told = true;
			near->Owed = false;
		}
	}

	std::vector<std::byte> ShardFollower::Claim() const {
		const auto near =
			std::ranges::find_if(Known, [&](const Near &each) { return each.Route.World == CrossedTo; });
		if (CrossedTo.empty() || near == Known.end()) return {};
		ShardFollowMessage message = near->Route;
		message.Kind = ShardFollowKind::Claim;
		return EncodeShardFollow(message);
	}

	std::optional<ShardFollowMessage> ShardFollower::Answer(std::span<const std::byte> bytes) const {
		ShardFollowMessage message;
		if (!DecodeShardFollow(bytes, message)) return std::nullopt;
		const bool answers =
			message.Kind == ShardFollowKind::Claimed || message.Kind == ShardFollowKind::Refused;
		if (!answers || message.World != CrossedTo) return std::nullopt;
		return message;
	}
}

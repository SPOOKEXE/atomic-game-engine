#pragma once

// How a client changes host when its player walks from one shard of a distributed
// world to the next.
//
// The client opens a second connection while its player is still some way from the
// border, and says so to the host it is on. Only then does a border let the player
// through. The player crosses inside its world as any body does, with a secret that
// client was told, and the client claims it on the connection it has open.
//
// ```
// host A                      client                     host B
//   Ask    ----------------------------------------------->      over the world bus
//          <----------------------------------------- Route
//   Route  ------------------>  dials  ----------------->
//                                      ---- Standby ---->      sends it nothing yet
//          <------- Ready ---
//   the player crosses the border: B has it from the next tick on
//   Crossed ----------------->         ----- Claim ----->
//                                      <--- Claimed ----       and then the world
// ```
//
// @tier L12 · shared

#include <engine/assets/Signature.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::game {

	// How near a border a player is when its client is told of the host behind it, in
	// metres.
	inline constexpr float SHARD_APPROACH_DISTANCE = 64.0f;
	// A client keeps a connection it has no use for yet for this long after it was
	// last told of it, and says it is still there this often.
	inline constexpr double SHARD_STANDBY_SECONDS = 20.0;
	inline constexpr double SHARD_REPEAT_SECONDS = 5.0;
	// How long a player waits in its new shard for its client, and a client for its
	// player.
	inline constexpr double SHARD_CLAIM_SECONDS = 10.0;

	enum class ShardFollowKind : uint8_t {
		// One host asks another where its clients are to connect.
		Ask,
		// The answer, and what the client is then told, with its secret.
		Route,
		// A client that only waits. It is sent no world until it claims a player.
		Standby,
		// The client can go to that shard at any moment.
		Ready,
		// Its player is in that shard now.
		Crossed,
		Claim,
		// The player the client has from now on, and the input it has had already.
		Claimed,
		Refused,
	};

	using ShardFollowToken = std::array<std::byte, 32>;

	// One message of the exchange above. Each kind carries only what it needs, and the
	// decoder refuses one without it.
	struct ShardFollowMessage {
		ShardFollowKind Kind = ShardFollowKind::Ask;
		// The shard the message is about, which is the one the player goes to.
		std::string World;
		// The client's own, for as long as its player lives.
		ShardFollowToken Token{};
		// Where to connect. No address is the machine the client is on already.
		uint16_t Port = 0;
		std::string Address;
		assets::PublicKey Identity;
		// The last input the shard before this one used.
		uint64_t InputThrough = 0;
		ecs::Entity Player;

		bool operator==(const ShardFollowMessage &) const = default;
	};

	// @return Nothing for a message that `DecodeShardFollow` would refuse.
	std::vector<std::byte> EncodeShardFollow(const ShardFollowMessage &message);
	bool DecodeShardFollow(std::span<const std::byte> bytes, ShardFollowMessage &out);

	// The client's side of the exchange, without its connections: it says which shards
	// are worth one, and what to say on each.
	class ShardFollower {
	  public:
		// As many borders as one place can be near in practice.
		static constexpr size_t MAXIMUM_ROUTES = 4;

		// One shard the client may cross into, and how far the two have got with it.
		struct Near {
			ShardFollowMessage Route;
			double HeardAt = 0.0;
			// Whether the host was told that the client can go there, and whether it is to
			// be told again, as it is each time it repeats the route.
			bool Told = false;
			bool Owed = true;
		};

		// Takes what the host says that serves the client now.
		//
		// @return False for a message that is not one of these.
		bool Hear(std::span<const std::byte> bytes, double nowSeconds);

		// The host is gone. A client that could have crossed may have done so already,
		// so it asks the nearest shard it is ready for.
		//
		// @return False when there is none, and the client has to join again.
		bool HostLost(double nowSeconds);

		// Whether the player has been on its way for longer than anybody waits for the
		// client, which then has to join again too.
		bool Overdue(double nowSeconds) const {
			return !CrossedTo.empty() && nowSeconds - CrossedAt >= SHARD_CLAIM_SECONDS;
		}

		// The shards to have a connection open to. Forgets those it was not told of
		// again.
		const std::vector<Near> &Shards(double nowSeconds);

		// What to tell the host about a shard whose connection is up, while it is owed.
		std::vector<std::byte> ReadyFor(std::string_view world) const;
		void MarkTold(std::string_view world);

		// The shard the player is in now, or empty while it is in the old one.
		const std::string &Crossed() const {
			return CrossedTo;
		}
		std::vector<std::byte> Claim() const;

		// Reads the answer to `Claim`.
		//
		// @return Nothing for any other message.
		std::optional<ShardFollowMessage> Answer(std::span<const std::byte> bytes) const;

		// Everything it knew was about the host it has left.
		void Arrived() {
			*this = {};
		}

	  private:
		Near *Find(std::string_view world);

		std::vector<Near> Known;
		std::string CrossedTo;
		double CrossedAt = 0.0;
	};
}

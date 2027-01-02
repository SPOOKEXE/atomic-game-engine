#pragma once

// What a bad network does, as numbers, and the named sets of them.
//
// `DirectionConditions` describes one direction of one link. `NetworkProfile`
// is a name and two directions. `LinkConditioner` turns the numbers and a seed
// into the fate of each datagram, and `LossyTransport` carries that fate out.
//
// **What a seed reproduces.** Loss, duplication, reordering and the jitter of
// the nth datagram depend on `n`, the conditions and the seed, and on nothing
// else. The queue and an interruption also depend on when the datagram was
// offered, so they reproduce when the caller's clock does: always on a virtual
// clock, and never exactly on a wall clock.
//
// @tier L11 · shared

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::net {

	// The conditions of one direction. The default changes nothing.
	//
	// @since v0.28
	struct DirectionConditions {
		// One-way delay, in seconds. A round trip is both directions added.
		double LatencySeconds = 0.0;

		// Extra delay for each datagram, uniform in `[0, JitterSeconds)`.
		// Unequal delays do not reorder: what is behind a late one waits with it,
		// as in the queues of a real path. `ReorderChance` reorders.
		double JitterSeconds = 0.0;

		// The chance that any one datagram is lost on its own, in `[0, 1]`.
		float LossChance = 0.0f;

		// The chance that a datagram starts a burst in which everything is
		// lost, and how many datagrams a burst lasts on average. This is the
		// two-state Gilbert model, and its long-run loss is
		// `chance * length / (1 + chance * length)`.
		//@{
		float BurstChance = 0.0f;
		float BurstDatagrams = 0.0f;
		//@}

		// The chance that a datagram arrives twice.
		float DuplicateChance = 0.0f;

		// The chance that a datagram is held until the one after it has passed.
		float ReorderChance = 0.0f;

		// What the link carries, in bytes per second. Zero is no limit.
		double BytesPerSecond = 0.0;

		// How much may wait for a limited link. A datagram that does not fit is
		// lost, as at a full router. Read only with `BytesPerSecond`.
		uint32_t QueueBytes = 64 * 1024;

		// When nothing gets through: from this long after the first datagram, for
		// this long, and again every so often. Zero length is no interruption
		// and zero `InterruptEverySeconds` is one interruption.
		//@{
		double InterruptAtSeconds = 0.0;
		double InterruptForSeconds = 0.0;
		double InterruptEverySeconds = 0.0;
		//@}

		// Whether any number here changes what a link does.
		bool Active() const;

		// The longest a datagram this link takes can wait: a full queue at a
		// limited rate, the latency and all of the jitter.
		double LongestWaitSeconds() const;

		// Whether the link is interrupted this long after its first datagram.
		bool Interrupted(double openSeconds) const;

		bool operator==(const DirectionConditions &) const = default;
	};

	// One number of `DirectionConditions` as a person writes it: the row a
	// profile file, a command line, a slider and a control tool all read.
	//
	// @since v0.28
	struct ConditionField {
		// The key, with its unit: `latency-ms`, `loss-percent`.
		std::string_view Key;
		std::string_view Summary;
		// The largest value taken. The smallest is zero for every field.
		double Maximum = 0.0;
		double (*Read)(const DirectionConditions &) = nullptr;
		void (*Write)(DirectionConditions &, double) = nullptr;
	};

	// Every field, in the order a profile is written.
	std::span<const ConditionField> ConditionFields();

	// Which direction, seen from the client.
	//
	// @since v0.28
	enum class LinkDirection : uint8_t {
		Up,	  ///< Client to server.
		Down, ///< Server to client.
	};

	// A named pair of directions.
	//
	// @since v0.28
	struct NetworkProfile {
		std::string Name = "off";
		DirectionConditions Up;
		DirectionConditions Down;

		bool Active() const {
			return Up.Active() || Down.Active();
		}

		bool operator==(const NetworkProfile &) const = default;
	};

	// The profiles this build knows, `off` first. The numbers are chosen to be
	// useful tests and are not measurements of any carrier.
	std::span<const NetworkProfile> PresetProfiles();

	// Limits on a profile file, which is untrusted input like any other.
	//@{
	inline constexpr size_t MAXIMUM_PROFILE_FILE_BYTES = 64 * 1024;
	inline constexpr size_t MAXIMUM_PROFILES = 64;
	inline constexpr size_t MAXIMUM_PROFILE_NAME = 32;
	//@}

	// Reads profiles from text.
	//
	//     [train]             # a name: a-z, 0-9 and '-'
	//     base = mobile       # optional, start from a known profile
	//     latency-ms = 80     # both directions
	//     down.loss-percent = 5
	//
	// The whole text is refused on the first thing that is wrong: an unknown
	// key, a value outside its range, a name used twice, or a size over the
	// limits.
	//
	// @param text  The file's contents.
	// @param into  Gets the profiles, after whatever it held. Untouched on
	//              failure. A `base` may name one of these or a preset.
	// @param error What was wrong, with its line.
	// @return `false` on failure.
	bool ParseProfiles(std::string_view text, std::vector<NetworkProfile> &into, std::string &error);

	// `ParseProfiles` over a file. A file over the size limit is not read.
	bool
	LoadProfiles(const std::filesystem::path &path, std::vector<NetworkProfile> &into, std::string &error);

	// Reads what a command line or a control call names: a profile, then any
	// number of changes to it, separated by commas.
	//
	//     mobile
	//     mobile,latency-ms=120,down.loss-percent=5
	//
	// @param spec   The text.
	// @param extra  Profiles from a file, looked in before the presets.
	// @param error  What was wrong.
	// @return The profile, or nothing.
	std::optional<NetworkProfile>
	ParseProfileSpec(std::string_view spec, std::span<const NetworkProfile> extra, std::string &error);

	// A profile as `ParseProfiles` reads it. Fields at zero are left out.
	std::string WriteProfile(const NetworkProfile &profile);

	// The same numbers on one line, for a log and a panel.
	std::string Summarise(const DirectionConditions &conditions);

	// The network one program simulates.
	//
	// @since v0.28
	struct NetworkSetup {
		NetworkProfile Profile;

		// Profiles read from a file, looked in before the presets.
		std::vector<NetworkProfile> Extra;

		uint32_t Seed = 1;

		// The options this was read from, for a process this one starts that
		// needs the same network.
		std::vector<std::string> Arguments;
	};

	// Why a datagram did not arrive.
	//
	// @since v0.28
	enum class LossCause : uint8_t {
		None,
		Chance,		 ///< `LossChance`.
		Burst,		 ///< `BurstChance`.
		Queue,		 ///< The limited link's queue was full.
		Interrupted, ///< The link was interrupted.
	};

	// What happens to one datagram.
	//
	// @since v0.28
	struct DatagramFate {
		LossCause Lost = LossCause::None;
		bool Duplicate = false;
		// Hold it until the next datagram has gone past.
		bool Reorder = false;
		// Seconds after it was offered that each copy arrives: time in the
		// queue, latency, and that copy's own jitter. The first copy may not
		// pass the datagrams before it, which is the caller's to hold it to.
		double DelaySeconds = 0.0;
		double DuplicateDelaySeconds = 0.0;
	};

	// Decides fates for one direction of one link, in the order datagrams are
	// offered. Holds no datagram and reads no clock.
	//
	// @since v0.28
	class LinkConditioner {
	  public:
		explicit LinkConditioner(const DirectionConditions &conditions = {}, uint32_t seed = 0);

		// The fate of the next datagram.
		//
		// @param bytes      Its size.
		// @param nowSeconds When it was offered, on the caller's clock. The
		//                   first call is when the link opened.
		DatagramFate Offer(size_t bytes, double nowSeconds);

		// Changes the conditions and keeps the count, so a change part way
		// through a run is as repeatable as the run. The interruption times
		// start again from the next datagram. The bytes that wait for the
		// link keep their place in its queue and leave at the new rate.
		//
		// @param nowSeconds The same clock as `Offer`'s.
		void SetConditions(const DirectionConditions &conditions, double nowSeconds);

		const DirectionConditions &Conditions() const {
			return Settings;
		}

		// Datagrams offered so far, which is the number the next one has.
		uint64_t Offered() const {
			return Number;
		}

		// Bytes waiting for a limited link at a time.
		double QueuedBytes(double nowSeconds) const;

	  private:
		bool Chance(float chance, uint32_t salt) const;

		DirectionConditions Settings;
		uint32_t Seed = 0;
		uint64_t Number = 0;
		bool InBurst = false;
		std::optional<double> OpenedAt;
		// When the limited link has sent everything it has taken.
		double ClearAt = 0.0;
	};
}

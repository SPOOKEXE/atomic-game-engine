#pragma once

// @tier L12 · shared

// The pose lane: part poses sent by per-client slot as a difference from a pose
// the receiver has acknowledged.
//
// A pose is the pose component's wire code, which this lane reads as three
// little-endian int16 position codes and one uint32 rotation code. The lane
// moves codes and never values, so the receiver decodes exactly the bytes the
// generic path would have carried and the result is bit for bit the same.
//
// A pose whose wire form is longer, because it is outside the position grid, has
// no code and crosses as an ordinary row. See `HasPoseCode`.
//
// One entry on the wire is a slot (LEB128), a header byte and a body:
//
// | Kind | Body |
// |---|---|
// | `Delta` | three axis differences, one or two bytes each (`wide`), then the rotation if changed |
// | `Same` | nothing: the code equals the baseline |
// | `Full` | the whole code |
// | `Bind` | the entity handle, then the whole code; ties the slot to that entity |
//
// The header holds the kind in bits 0 and 1, the rotation flag in bit 2, the
// wide flag in bit 3 and, for `Delta` and `Same`, the baseline's age in
// publication revisions in bits 4 to 7.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::replication {

	// Bytes in one pose code.
	inline constexpr size_t POSE_CODE_BYTES = 10;

	// One pose's wire code.
	using PoseCode = std::array<std::byte, POSE_CODE_BYTES>;

	// Whether these bytes are a pose. The first axis at the lowest int16 is the
	// mark a longer wire form starts with, so it is never one, and neither end
	// of the lane carries it.
	constexpr bool HasPoseCode(const PoseCode &code) {
		return code[0] != std::byte{0x00} || code[1] != std::byte{0x80};
	}

	// What stands for a pose that has no code.
	inline constexpr PoseCode NO_POSE_CODE{std::byte{0x00}, std::byte{0x80}};

	// The oldest baseline an entry may name, in publication revisions.
	inline constexpr uint64_t POSE_MAXIMUM_AGE = 15;

	// The most slots one client may hold. Bounds a receiver's slot table.
	inline constexpr uint32_t MAXIMUM_POSE_SLOTS = 1u << 20;

	// Bit in `Applied::Lanes` that says the sender decodes pose entries.
	inline constexpr uint8_t LANE_POSES = 1;

	// How an entry names its pose.
	enum class PoseKind : uint8_t {
		Delta,
		Same,
		Full,
		Bind,
	};

	// Appends one entry.
	//
	// @param writer   Where the bytes go.
	// @param slot     The receiver's slot.
	// @param code     The pose to send.
	// @param baseline The acknowledged code `age` revisions back, or null for none.
	// @param age      Revisions between the baseline and this publication.
	// @param bind     The entity to tie the slot to, or the null entity once the
	//                 receiver holds the binding.
	// @return The kind written.
	PoseKind WritePose(
		core::ByteWriter &writer,
		uint32_t slot,
		const PoseCode &code,
		const PoseCode *baseline,
		uint64_t age,
		ecs::Entity bind
	);

	// What a receiver holds per slot, and how it turns entries back into codes.
	class PoseSlots {
	  public:
		// Reads `count` entries received in publication `revision`.
		//
		// Each entry that resolves appends its entity to `entities` and its code
		// to `codes`. An entry that names a slot with no binding, a baseline this
		// receiver no longer holds, or a binding newer than `revision` is skipped
		// and counted in `missed`.
		//
		// @return `false` when the bytes are not `count` well-formed entries.
		bool Read(
			std::span<const std::byte> bytes,
			uint32_t count,
			uint64_t revision,
			std::vector<ecs::Entity> &entities,
			std::vector<std::byte> &codes,
			size_t &missed
		);

		// Forgets every binding.
		void Clear() {
			Slots.clear();
		}

	  private:
		// Codes kept per slot, enough for `POSE_MAXIMUM_AGE` plus reordering.
		static constexpr size_t KEPT = 16;

		struct Slot {
			ecs::Entity Entity;
			// The revision of the first binding to this entity.
			uint64_t BoundRevision = 0;
			// Received codes by revision, oldest overwritten first.
			std::array<uint64_t, KEPT> Revisions{};
			std::array<PoseCode, KEPT> Codes{};
			uint8_t Next = 0;
		};

		std::vector<Slot> Slots;
	};
}

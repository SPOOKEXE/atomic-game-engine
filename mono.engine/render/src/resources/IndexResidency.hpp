#pragma once

// Per-camera draw-order residency across the device's in-flight frame window.
//
// Instance payloads live in stable world slots. A view consumes only this uint
// whitelist, so keeping one acknowledged copy per device buffer lets a still
// camera submit no index traffic and a membership edit copy only the changed
// entries.

#include "resources/InstanceResidency.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {

	class IndexResidency {
	  public:
		static constexpr uint32_t VERSIONS = 3;

		// Finds what the version's buffer lacks of a whitelist.
		//
		// @param standing How many indices at the front `stamp` speaks of.
		// @param stamp    A number that promises the same indices there while it and `standing`
		//                 stay the same, so that they are not compared, or zero for no promise.
		void Plan(
			uint32_t version,
			std::span<const uint32_t> indices,
			bool bufferReplaced,
			size_t standing = 0,
			uint64_t stamp = 0
		);
		void Acknowledge();

		std::span<const InstanceUploadRange> DirtyRanges() const {
			return Ranges;
		}

		uint32_t DirtyCount() const {
			return Dirty;
		}

		uint32_t Version() const {
			return PendingVersion;
		}

	  private:
		struct VersionState {
			std::vector<uint32_t> Indices;
			bool Initialised = false;
			// The promise the front of `Indices` was acknowledged under.
			size_t Standing = 0;
			uint64_t Stamp = 0;
		};
		struct RangeScratch {
			std::vector<InstanceUploadRange> Ranges;
		};

		void AddRange(uint32_t first, uint32_t count);

		std::array<VersionState, VERSIONS> States;
		std::vector<RangeScratch> Chunks;
		std::vector<InstanceUploadRange> Ranges;
		std::span<const uint32_t> Pending;
		size_t PendingStanding = 0;
		uint64_t PendingStamp = 0;
		uint32_t PendingVersion = 0;
		uint32_t Dirty = 0;
	};
}

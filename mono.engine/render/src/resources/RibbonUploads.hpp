#pragma once

// Which of a ribbon stream's vertices the device lacks.
//
// The face images are the head of every stream and mostly stand still, and a
// world can have hundreds of thousands of their vertices. Their chunks say what
// they are by revision, so a chunk the buffer holds already stays there. What
// follows the head is made again for every picture and crosses every time.
//
// One buffer serves every view. A view of another world has other revisions, so
// it takes the places of the first one's, and the first view's next plan finds
// them gone.

#include <engine/effects/Ribbon.hpp>

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {

	class RibbonUploads {
	  public:
		struct Range {
			uint32_t First = 0;
			uint32_t Count = 0;
		};

		// Lists what has to cross for a stream to be there whole.
		//
		// @param vertices How many the stream has.
		// @param faces    Which of them are face images, or null when nobody
		//                 knows, and then all of them cross.
		// @return Ranges in order, none of them touching the next.
		std::span<const Range> Plan(uint32_t vertices, const effects::FaceImageStretch *faces) {
			constexpr uint32_t CHUNK = static_cast<uint32_t>(effects::FACE_IMAGE_CHUNK * 4);
			Ranges.clear();
			Staged.clear();
			const uint32_t head = faces == nullptr ? 0 : std::min(faces->Vertices, vertices);
			if (faces != nullptr) Staged = faces->VertexRevisions;
			for (uint32_t chunk = 0; chunk * CHUNK < head; chunk++)
				if (chunk >= Resident.size() || Resident[chunk] != Staged[chunk])
					Add(chunk * CHUNK, std::min(CHUNK, head - chunk * CHUNK));
			if (vertices > head) Add(head, vertices - head);
			Whole = Ranges.size() == 1 && Ranges.front().Count == vertices;
			return Ranges;
		}

		// What the last plan listed.
		std::span<const Range> Planned() const {
			return Ranges;
		}

		// Whether that is all of it, so the old contents may be dropped.
		bool Replaces() const {
			return Whole;
		}

		// Says that the planned ranges are on their way.
		void Commit() {
			Resident = Staged;
			Ranges.clear();
		}

		// Says that the buffer holds nothing anybody may count on.
		void Forget() {
			Resident.clear();
		}

	  private:
		void Add(uint32_t first, uint32_t count) {
			if (!Ranges.empty() && Ranges.back().First + Ranges.back().Count == first)
				Ranges.back().Count += count;
			else
				Ranges.push_back({first, count});
		}

		std::vector<Range> Ranges;
		std::vector<uint64_t> Resident;
		std::vector<uint64_t> Staged;
		bool Whole = false;
	};
}

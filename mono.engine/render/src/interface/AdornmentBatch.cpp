#include "interface/AdornmentBatch.hpp"

#include <glm/packing.hpp>
#include <glm/vec4.hpp>

#include <algorithm>

namespace engine::render {
	namespace {
		uint32_t PackedColour(const core::Color3 &colour, float transparency) {
			// Clamps each channel, so an authored colour past one stays in range.
			return glm::packUnorm4x8(glm::vec4{colour.R, colour.G, colour.B, 1.0f - transparency});
		}
	}

	size_t PackAdornments(
		std::span<const AdornmentLine> lines,
		std::span<const AdornmentFace> faces,
		std::span<const AdornmentFace> hosted,
		std::vector<AdornmentRecord> &records
	) {
		records.clear();
		size_t dropped = 0;
		const auto add = [&](const AdornmentRecord &record) {
			if (records.size() < MAX_ADORNMENT_RECORDS)
				records.push_back(record);
			else
				dropped++;
		};
		for (const bool alwaysOnTop : {false, true}) {
			for (const std::span<const AdornmentFace> list : {faces, hosted})
				for (const AdornmentFace &face : list) {
					if (face.AlwaysOnTop != alwaysOnTop || !(face.Transparency < 1.0f)) continue;
					add({
						.A = face.Corners[0],
						.Thickness = AdornmentRecord::FACE,
						.B = face.Corners[1],
						.Colour = PackedColour(face.Colour, face.Transparency),
						.C = face.Corners[2],
						.AlwaysOnTop = alwaysOnTop ? 1u : 0u,
						.D = face.Corners[3],
					});
				}
			for (const AdornmentLine &line : lines) {
				if (line.AlwaysOnTop != alwaysOnTop || !(line.Transparency < 1.0f) || line.From == line.To)
					continue;
				add({
					.A = line.From,
					.Thickness = std::max(line.Thickness, 0.0f),
					.B = line.To,
					.Colour = PackedColour(line.Colour, line.Transparency),
					.C = {},
					.AlwaysOnTop = alwaysOnTop ? 1u : 0u,
					.D = {},
				});
			}
		}
		return dropped;
	}
}

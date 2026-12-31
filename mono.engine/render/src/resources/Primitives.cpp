#include "resources/Primitives.hpp"

#include "RenderTypes.hpp"

#include <algorithm>
#include <cmath>

namespace engine::render {
	AtlasQuadrant SunCascadeQuadrant(uint32_t resolution, uint32_t place, uint32_t places) {
		const auto tile = static_cast<float>(resolution);
		const float share = 1.0f / static_cast<float>(places);

		AtlasQuadrant quadrant;
		quadrant.Y = 0.0f;
		quadrant.Width = static_cast<float>(SUN_CASCADE_TILES) * tile;
		quadrant.Height = static_cast<float>(SUN_CASCADE_TILES) * tile;
		quadrant.X = static_cast<float>(place) * quadrant.Width;
		quadrant.Window = glm::vec4{share, 1.0f, share * static_cast<float>(place), 0.0f};
		return quadrant;
	}

	bool CanvasFacesViewer(const core::Vector3 &normal, const core::Vector3 &toViewer) {
		return normal.Dot(toViewer) > 0.0f;
	}

	bool MayBeSeen(
		const glm::mat4 &viewProjection,
		const core::Vector3 &corner,
		const core::Vector3 &across,
		const core::Vector3 &down
	) {
		// How many corners are beyond each side. One that is no number is beyond none.
		int left = 0, right = 0, above = 0, below = 0, behind = 0;
		for (int index = 0; index < 4; ++index) {
			const core::Vector3 at =
				corner + across * (index % 2 == 0 ? 0.0f : 1.0f) + down * (index < 2 ? 0.0f : 1.0f);
			const glm::vec4 seen = viewProjection * glm::vec4{at.X, at.Y, at.Z, 1.0f};
			left += seen.x < -seen.w ? 1 : 0;
			right += seen.x > seen.w ? 1 : 0;
			below += seen.y < -seen.w ? 1 : 0;
			above += seen.y > seen.w ? 1 : 0;
			behind += seen.w <= 0.0f ? 1 : 0;
		}
		return std::max({left, right, above, below, behind}) < 4;
	}

	float CanvasPixelsPerStud(
		const glm::mat4 &viewProjection,
		const core::Vector3 &anchor,
		const core::Vector3 &up,
		float canvasHeight
	) {
		const glm::vec4 projectedAnchor = viewProjection * glm::vec4{anchor.X, anchor.Y, anchor.Z, 1.0f};
		const core::Vector3 oneUp = anchor + up;
		const glm::vec4 projectedUp = viewProjection * glm::vec4{oneUp.X, oneUp.Y, oneUp.Z, 1.0f};

		// **`abs` on the w as well as on the difference.** A point behind the eye
		// projects with a negative w, and dividing by it flips the sign of a
		// height that is about to be divided into a size.
		const float perStud = std::abs(
								  projectedUp.y / std::max(std::abs(projectedUp.w), 1.0e-5f) -
								  projectedAnchor.y / std::max(std::abs(projectedAnchor.w), 1.0e-5f)
							  ) *
							  canvasHeight * 0.5f;
		return std::max(perStud, 1.0e-5f);
	}

	float ShrunkSignOpacity(float pixels, float canvasHeight) {
		const auto between = [](float value, float none, float all) {
			const float along = std::clamp((value - none) / (all - none), 0.0f, 1.0f);
			return along * along * (3.0f - 2.0f * along);
		};
		// By how much it shrank, and by its height for a wide board that can still be made out.
		return std::max(
			between(pixels / std::max(canvasHeight, 1.0f), 0.3f, 0.5f), between(pixels, 12.0f, 24.0f)
		);
	}

	SpatialQuad BillboardQuad(
		const core::Vector3 &anchor,
		const core::Vector3 &right,
		const core::Vector3 &up,
		const core::Vector3 &toCamera,
		const core::Vector2 &studs,
		const core::Vector2 &pixels,
		float pixelsPerStud,
		const core::Vector3 &towardsDefault
	) {
		const float usable = std::max(pixelsPerStud, 1.0e-5f);
		const core::Vector2 worldSize{
			studs.X + pixels.X / usable,
			studs.Y + pixels.Y / usable,
		};

		SpatialQuad quad;

		// **`AxisY` runs down the image**, because a canvas is laid out in
		// interface pixels and `interface_spatial.vert` reads `v` from the top.
		// That is why `Normal` is carried separately rather than derived from the
		// axes: their cross product points away from the eye.
		quad.AxisX = right * worldSize.X;
		quad.AxisY = up * -worldSize.Y;
		quad.Origin = anchor - quad.AxisX * 0.5f - quad.AxisY * 0.5f;

		const float distance = toCamera.Magnitude();
		quad.Normal = distance > 0.0f ? toCamera / distance : towardsDefault;
		return quad;
	}
}

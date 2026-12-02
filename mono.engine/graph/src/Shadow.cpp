#include "StableFilter.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/Shadow.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace engine::graph {

	namespace {
		glm::vec3 ToGlm(const core::Vector3 &value) {
			return glm::vec3{value.X, value.Y, value.Z};
		}

		// The bound of nothing, in one place because two of them answer the
		// same question.
		//
		// A unit box rather than an inverted one. Nothing here accumulates from
		// an empty sentinel - `AABB.hpp` says so and says why - and a caller
		// handed an inverted box would fit a light to a volume that contains
		// nothing.
		core::AABB BoundsOfNothing() {
			return core::AABB::FromCentre(core::Vector3::Zero, core::Vector3::One);
		}
	}

	core::AABB BoundsOfAll(std::span<const scene::DrawInstance> instances) {
		// A pass over the whole draw list rather than the culled set, which
		// is deliberate and is why it is worth a row of its own: it does not
		// get cheaper when the camera turns away.
		//
		// **The renderer does not take this path; `CullAndBound` does the same
		// walk beside the frustum test.** So a profile with no `graph.light-bounds`
		// row in it has not lost the work - look for `graph.cull-bound`. This
		// stays the entry point for a caller that wants the bound alone, and it
		// is what the tests pin.
		ENGINE_PROFILE_CAT("graph.light-bounds", core::ProfileCategory::Render);

		if (instances.empty()) {
			return BoundsOfNothing();
		}

		core::AABB bounds = BoundsOf(instances[0]);
		for (size_t index = 1; index < instances.size(); index++) {
			bounds = bounds.Union(BoundsOf(instances[index]));
		}
		return bounds;
	}

	size_t CullAndBound(
		std::span<const scene::DrawInstance> instances,
		const Frustum &frustum,
		std::vector<uint32_t> &visible,
		core::AABB &bounds
	) {
		// One row where there used to be two - `graph.cull` and
		// `graph.light-bounds` - because there is now one walk. Still a pass
		// over the whole draw list that does not get cheaper when the camera
		// turns away: culling decides what is *drawn*, not what is *looked at*.
		ENGINE_PROFILE_CAT("graph.cull-bound", core::ProfileCategory::Render);

		if (instances.empty()) {
			ENGINE_PROFILE_CAT("cull-bound.empty", core::ProfileCategory::Render);
			visible.clear();
			bounds = BoundsOfNothing();
			return 0;
		}

		if (instances.size() < detail::FILTER_PARALLEL_MINIMUM) {
			ENGINE_PROFILE_CAT("cull-bound.serial scan", core::ProfileCategory::Render);
			visible.clear();
			visible.reserve(instances.size());
			core::AABB total = BoundsOf(instances[0]);
			if (frustum.Intersects(total)) {
				visible.push_back(0);
			}
			for (size_t index = 1; index < instances.size(); index++) {
				const core::AABB box = BoundsOf(instances[index]);
				total = total.Union(box);
				if (frustum.Intersects(box)) {
					visible.push_back(static_cast<uint32_t>(index));
				}
			}
			bounds = total;
			return visible.size();
		}

		struct Chunk {
			std::vector<uint32_t> Visible;
			core::AABB Bounds;
		};
		static thread_local std::vector<Chunk> chunks;
		std::vector<Chunk> &scratch = chunks;
		const size_t chunkCount = (instances.size() + detail::FILTER_GRAIN - 1) / detail::FILTER_GRAIN;
		{
			ENGINE_PROFILE_CAT("cull-bound.parallel setup", core::ProfileCategory::Render);
			scratch.resize(chunkCount);
		}

		{
			ENGINE_PROFILE_CAT("cull-bound.parallel scan", core::ProfileCategory::Render);
			parallel::Jobs::For(
				chunkCount,
				1,
				[&](size_t firstChunk, size_t lastChunk) {
					for (size_t chunkIndex = firstChunk; chunkIndex < lastChunk; chunkIndex++) {
						const size_t begin = chunkIndex * detail::FILTER_GRAIN;
						const size_t end = std::min(begin + detail::FILTER_GRAIN, instances.size());
						Chunk &chunk = scratch[chunkIndex];
						chunk.Visible.clear();
						chunk.Visible.reserve(end - begin);
						chunk.Bounds = BoundsOf(instances[begin]);
						if (frustum.Intersects(chunk.Bounds)) {
							chunk.Visible.push_back(static_cast<uint32_t>(begin));
						}
						for (size_t index = begin + 1; index < end; index++) {
							const core::AABB box = BoundsOf(instances[index]);
							chunk.Bounds = chunk.Bounds.Union(box);
							if (frustum.Intersects(box)) {
								chunk.Visible.push_back(static_cast<uint32_t>(index));
							}
						}
					}
				},
				2
			);
		}

		{
			ENGINE_PROFILE_CAT("cull-bound.parallel merge", core::ProfileCategory::Render);
			visible.clear();
			visible.reserve(instances.size());
			core::AABB total = scratch[0].Bounds;
			for (size_t chunkIndex = 0; chunkIndex < chunkCount; chunkIndex++) {
				const Chunk &chunk = scratch[chunkIndex];
				if (chunkIndex > 0) {
					total = total.Union(chunk.Bounds);
				}
				visible.insert(visible.end(), chunk.Visible.begin(), chunk.Visible.end());
			}
			bounds = total;
		}

		return visible.size();
	}

	glm::mat4 FitDirectionalLight(const core::AABB &bounds, const core::Vector3 &direction, uint32_t texels) {
		const float length = direction.Magnitude();
		if (length <= 0.0f) {
			// The identity shadows nothing, which is the conservative answer: a
			// caller with no light direction has a bug, and a scene rendered
			// entirely in shadow would hide it behind a symptom that looks like
			// a renderer fault.
			ENGINE_WARN_EVERY(1.0, "the directional light has no direction; it casts no shadow");
			return glm::mat4{1.0f};
		}

		const core::Vector3 forward = direction / length;
		glm::vec3 centre = ToGlm(bounds.Centre());

		// The radius of the scene's bounding sphere, which is what makes the
		// fit **rotation-invariant**: a box fitted axis by axis changes size as
		// the light turns, and a shadow map that resizes every frame makes its
		// edges crawl. The sphere does not care which way the light points.
		float radius = std::max(bounds.Size().Magnitude() * 0.5f, 1.0e-3f);

		// An up vector that is not the light direction. Straight down is the
		// ordinary case for a sun, and `lookAt` with parallel arguments
		// produces a matrix full of NaN rather than an error.
		const glm::vec3 up =
			std::abs(forward.Y) > 0.99f ? glm::vec3{0.0f, 0.0f, 1.0f} : glm::vec3{0.0f, 1.0f, 0.0f};

		if (texels != 0) {
			// A per-frame exact fit turns a moving eye rig into a moving raster
			// grid. Round the radius in light-map-sized steps, then pad it for the
			// half-texel centre snap below so no corner is clipped at a grid edge.
			const float texelCount = static_cast<float>(texels);
			const float logRadius = std::log2(radius);
			const float radiusStep = 2.0f / texelCount;
			radius = std::exp2(std::ceil(logRadius / radiusStep) * radiusStep);
			radius /= 1.0f - std::sqrt(0.5f) * 2.0f / texelCount;

			// `lookAt` supplies a stable light basis. Snap the target in that basis,
			// not in world X/Z, because an oblique sun's texels are oblique too.
			const glm::mat3 lightBasis = glm::mat3(glm::lookAt(-ToGlm(forward), glm::vec3{}, up));
			glm::vec3 lightCentre = lightBasis * centre;
			const float texelSize = radius * 2.0f / texelCount;
			lightCentre.x = std::round(lightCentre.x / texelSize) * texelSize;
			lightCentre.y = std::round(lightCentre.y / texelSize) * texelSize;
			// Along the light too, so an eye-centred domain keeps its depth mapping
			// still as well as its raster. The radius pad above covers this half texel.
			lightCentre.z = std::round(lightCentre.z / texelSize) * texelSize;
			centre = glm::transpose(lightBasis) * lightCentre;
		}

		// Placed a full radius back from the centre, so nothing that casts is
		// behind the near plane. Not "far enough": exactly the distance that
		// makes the near plane touch the sphere.
		const glm::vec3 eye = centre - ToGlm(forward) * radius;

		const glm::mat4 view = glm::lookAt(eye, centre, up);

		// **`glm::orthoZO`, not `glm::ortho`.** The engine pins
		// `GLM_FORCE_DEPTH_ZERO_TO_ONE` for Vulkan, and the unsuffixed name
		// follows that define - but naming the convention here means this stays
		// right if the define ever moves, and the alternative is a depth
		// comparison that is half a unit out and shadows the whole scene.
		const glm::mat4 projection = glm::orthoZO(-radius, radius, -radius, radius, 0.0f, radius * 2.0f);

		return projection * view;
	}

	core::AABB DirectionalShadowDomain(const core::AABB &world, const core::Vector3 &eye, float reach) {
		const float worldRadius = world.Size().Magnitude() * 0.5f;
		if (!(reach > 0.0f) || !(worldRadius > reach * 2.0f)) return world;
		// `FitDirectionalLight` takes half the box diagonal as its radius, and a
		// cube's half diagonal is its half side times sqrt(3).
		const float half = reach / std::sqrt(3.0f);
		return core::AABB::FromCentre(eye, core::Vector3{half, half, half});
	}

	glm::mat4 FitPortalLight(
		const core::AABB &bounds,
		const core::Vector3 &centre,
		const core::Vector3 &first,
		const core::Vector3 &second,
		const core::Vector3 &direction
	) {
		const float length = direction.Magnitude();
		if (length <= 0.0f) {
			ENGINE_WARN_EVERY(1.0, "the portal light has no direction; it casts no shadow");
			return glm::mat4{1.0f};
		}

		const core::Vector3 forward = direction / length;

		// **How far the rectangle reaches across the light**, which is what the
		// sides of the box are fitted to. Four corners projected onto the light's
		// own right and up, and the extreme of each - the same min and max over
		// four projected positions that fits a surface camera to a pane, for the
		// same reason: a rectangle seen at an angle is not its own width.
		const glm::vec3 ahead = ToGlm(forward);
		const glm::vec3 up =
			std::abs(forward.Y) > 0.99f ? glm::vec3{0.0f, 0.0f, 1.0f} : glm::vec3{0.0f, 1.0f, 0.0f};

		const glm::vec3 right = glm::normalize(glm::cross(ahead, up));
		const glm::vec3 above = glm::cross(right, ahead);

		float halfWide = 0.0f;
		float halfHigh = 0.0f;
		for (int corner = 0; corner < 4; corner++) {
			const float alongFirst = (corner & 1) != 0 ? 1.0f : -1.0f;
			const float alongSecond = (corner & 2) != 0 ? 1.0f : -1.0f;

			const glm::vec3 offset = ToGlm(first) * alongFirst + ToGlm(second) * alongSecond;
			halfWide = std::max(halfWide, std::abs(glm::dot(offset, right)));
			halfHigh = std::max(halfHigh, std::abs(glm::dot(offset, above)));
		}

		// A rectangle with no area is a pane nobody can see through, and a beam
		// of no width would divide by nothing on the way to a projection.
		if (halfWide <= 1.0e-4f || halfHigh <= 1.0e-4f) {
			ENGINE_DEBUG_EVERY(
				1.0,
				"the portal aperture is {} by {} across the light; it casts no shadow",
				halfWide,
				halfHigh
			);
			return glm::mat4{1.0f};
		}

		const glm::vec3 middle = ToGlm(centre);

		// **The depth is measured from the aperture, not from the scene's
		// centre.** A room may be a long way from the pane while its own bound is
		// small. Using only the bound's radius then ends the map in the middle of
		// the room, and the shader's out-of-range-is-lit rule exposes that far
		// plane as a hard line across every receiver.
		float nearest = 0.0f;
		float farthest = 0.0f;
		for (int corner = 0; corner < 8; corner++) {
			const glm::vec3 point{
				(corner & 1) != 0 ? bounds.Maximum.X : bounds.Minimum.X,
				(corner & 2) != 0 ? bounds.Maximum.Y : bounds.Minimum.Y,
				(corner & 4) != 0 ? bounds.Maximum.Z : bounds.Minimum.Z,
			};
			const float along = glm::dot(point - middle, ahead);
			nearest = std::min(nearest, along);
			farthest = std::max(farthest, along);
		}

		// A point exactly on a depth plane is vulnerable to the float error of
		// the matrix product. One ten-thousandth of the fitted interval costs no
		// meaningful precision and keeps the scene's outermost caster inside it.
		const float depthPadding = std::max((farthest - nearest) * 1.0e-4f, 1.0e-3f);
		nearest -= depthPadding;
		farthest += depthPadding;

		const glm::vec3 eye = middle + ahead * nearest;

		const glm::mat4 view = glm::lookAt(eye, eye + ahead, up);
		const glm::mat4 projection =
			glm::orthoZO(-halfWide, halfWide, -halfHigh, halfHigh, 0.0f, farthest - nearest);

		return projection * view;
	}
}

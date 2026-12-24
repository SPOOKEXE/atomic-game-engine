#include "SceneDepth.hpp"

#include <engine/graph/Frustum.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <random>

TEST_SUITE_ID("engine.render.scene-depth-matrix")

using namespace engine;
using namespace engine::render;

// A float matrix has too few digits for a far plane that is a million near planes off, so this looks
// from many places, up to a day's walk from the origin.
TEST_CASE("nothing before the far plane is cut off, and its place is found again", "[render]") {
	std::mt19937 random(3);
	std::uniform_real_distribution<float> any(-1.0f, 1.0f);
	const auto way = [&] {
		const float x = any(random), y = any(random), z = any(random);
		return glm::normalize(glm::vec3(x, y, z));
	};
	for (const float nearPlane : {0.01f, 0.1f, 1.0f})
		for (const float farPlane : {5000.0f, 120'000.0f})
			for (const float out : {0.0f, 2000.0f, 18'000.0f}) {
				// A centimetre is five steps of a float this far out, too few for the eye's own place.
				if (nearPlane == 0.01f && farPlane == 5000.0f && out == 18'000.0f) continue;
				INFO("near " << nearPlane << ", far " << farPlane << ", " << out << " m from the origin");
				uint32_t cut = 0, culled = 0, disordered = 0;
				double worst = 0.0;
				for (int look = 0; look < 500; ++look) {
					const glm::vec3 eye = way() * out, ahead = way(), to = eye + ahead * 10.0f;
					const core::CFrame frame =
						core::CFrame::LookAt({eye.x, eye.y, eye.z}, {to.x, to.y, to.z});
					scene::Camera lens;
					lens.FieldOfViewRadians = 0.9f, lens.NearPlane = nearPlane, lens.FarPlane = farPlane;
					const glm::mat4 camera = scene::ResolveCamera(frame, lens, 1.7f).ViewProjection;
					const graph::Frustum frustum = graph::Frustum::FromViewProjection(camera);
					const glm::dmat4 drawn(std::bit_cast<glm::mat4>(PassClip::OfScene(camera)));
					const glm::dmat4 back(PassUnclip::OfScene(camera).Matrix());
					double before = 2.0;
					for (const double share : {0.01, 0.3, 0.7, 0.99}) {
						const double away = double(farPlane) * share;
						const glm::dvec3 at = glm::dvec3(eye) + glm::dvec3(ahead) * away;
						culled += frustum.Contains({float(at.x), float(at.y), float(at.z)}) ? 0 : 1;
						const glm::dvec4 clip = drawn * glm::dvec4(at, 1.0);
						const glm::dvec3 seen = glm::dvec3(clip) / clip.w;
						cut += seen.z > double(SceneDepth::EMPTY) ? 0 : 1;
						disordered += seen.z < before ? 0 : 1;
						before = seen.z;
						const glm::dvec4 place = back * glm::dvec4(seen, 1.0);
						const double found =
							glm::dot(glm::dvec3(place) / place.w - glm::dvec3(eye), glm::dvec3(ahead));
						worst = std::max(worst, std::abs(found / away - 1.0));
					}
				}
				CHECK(cut == 0);
				CHECK(culled == 0);
				CHECK(disordered == 0);
				CHECK(worst < 0.01);
			}
}

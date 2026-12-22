#include <engine/scene/Enums.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scene.enums")

using engine::scene::BodyKind;
using engine::scene::Describe;
using engine::scene::NormalId;
using engine::scene::NormalOf;
using engine::scene::ShapeKind;

TEST_CASE("every body and shape kind has a distinct name and a pinned byte", "[scene][enums]") {
	// A `?` in a log is a value somebody has to trace back to a switch, and
	// two kinds sharing a name make a log ambiguous when somebody reads it.
	const std::vector<std::string_view> names{
		Describe(BodyKind::Static),
		Describe(BodyKind::Kinematic),
		Describe(BodyKind::Dynamic),
		Describe(ShapeKind::Box),
		Describe(ShapeKind::Sphere),
		Describe(ShapeKind::Cylinder),
		Describe(ShapeKind::Hull),
		Describe(ShapeKind::Mesh),
		Describe(ShapeKind::Capsule),
		Describe(ShapeKind::Compound),
	};
	for (const std::string_view name : names) {
		CHECK(name != "?");
	}
	const std::unordered_set<std::string_view> unique(names.begin(), names.end());
	CHECK(unique.size() == names.size());

	// `RigidBody` and `Collider` are laid out around these being a byte each
	// with named padding after. Widening one reopens an unnamed hole in a
	// component a snapshot writes raw.
	CHECK(sizeof(BodyKind) == 1);
	CHECK(sizeof(ShapeKind) == 1);
	CHECK(static_cast<uint8_t>(BodyKind::Static) == 0);
	CHECK(static_cast<uint8_t>(ShapeKind::Box) == 0);
	CHECK(static_cast<uint8_t>(ShapeKind::Sphere) == 1);
	CHECK(static_cast<uint8_t>(ShapeKind::Cylinder) == 2);
	CHECK(static_cast<uint8_t>(ShapeKind::Hull) == 3);
	CHECK(static_cast<uint8_t>(ShapeKind::Mesh) == 4);
	CHECK(static_cast<uint8_t>(ShapeKind::Capsule) == 5);
	CHECK(static_cast<uint8_t>(ShapeKind::Compound) == 6);
}

TEST_CASE("faces have Roblox's names, ordinals and opposite unit normals", "[scene][enums]") {
	// Roblox's spelling, which a ported script uses: `Top` and `Bottom` rather
	// than Up and Down. The ordinals are a format, because `SurfaceCamera::Face`
	// stores one in a trivially copied component, so a `Face` of 1 means `Top`
	// in a file this engine wrote and in one it did not.
	const std::array<std::pair<NormalId, std::string_view>, 6> faces{{
		{NormalId::Right, "Right"},
		{NormalId::Top, "Top"},
		{NormalId::Back, "Back"},
		{NormalId::Left, "Left"},
		{NormalId::Bottom, "Bottom"},
		{NormalId::Front, "Front"},
	}};
	for (size_t ordinal = 0; ordinal < faces.size(); ordinal++) {
		const auto [face, name] = faces[ordinal];
		INFO("ordinal " << ordinal);
		CHECK(static_cast<size_t>(face) == ordinal);
		CHECK(std::string_view(Describe(face)) == name);
		// A unit vector, so the reflection arithmetic can divide by a length
		// it already knows is one.
		CHECK(NormalOf(face).MagnitudeSquared() == 1.0f);
	}

	// A sign is the one mistake that matters: a face whose normal points the
	// wrong way puts a mirror's reflection behind the pane.
	CHECK(NormalOf(NormalId::Right) == -NormalOf(NormalId::Left));
	CHECK(NormalOf(NormalId::Top) == -NormalOf(NormalId::Bottom));
	CHECK(NormalOf(NormalId::Back) == -NormalOf(NormalId::Front));
}

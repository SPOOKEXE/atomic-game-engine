// Resident instance precision and byte layout, checked against independent double rotations.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <presentation/InstancePacking.hpp>

TEST_SUITE_ID("engine.render.instancepacking")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::Color3;
using engine::core::Vector3;
using engine::render::GpuInstance;
using engine::render::MeshEntry;
using engine::render::ModelMatrixOf;
using engine::render::PackAppearance;
using engine::render::PackColour;
using engine::render::PackRotation;
using engine::render::ToGpu;
using engine::render::UnpackAlphaCutoff;
using engine::render::UnpackAlphaMode;
using engine::render::UnpackColour;
using engine::render::UnpackResampleMode;
using engine::render::UnpackRotation;
using engine::scene::DrawInstance;

namespace {
	// An unpacked model matrix built from the draw row in full float: the
	// baseline the accuracy case measures against, written out so a reader can
	// check it against the packed path line by line.
	glm::mat4 ReferenceModel(const DrawInstance &instance, const MeshEntry &mesh) {
		const auto stretch = [](float half, float extent) {
			return extent > 1e-6f ? half / extent : half * 2.0f;
		};
		const glm::vec3 scale{
			stretch(instance.HalfExtent.X, mesh.Extent.X),
			stretch(instance.HalfExtent.Y, mesh.Extent.Y),
			stretch(instance.HalfExtent.Z, mesh.Extent.Z),
		};

		glm::mat4 model = instance.Frame.ToMatrix();
		model[0] *= scale.x;
		model[1] *= scale.y;
		model[2] *= scale.z;

		const glm::vec3 centre{mesh.Centre.X, mesh.Centre.Y, mesh.Centre.Z};
		model[3] -= glm::vec4(glm::mat3(model) * centre, 0.0f);
		return model;
	}

	// A mesh whose own box is the unit cube about its origin, which is what every
	// built-in shape is.
	MeshEntry UnitMesh() {
		MeshEntry mesh;
		mesh.Centre = Vector3(0.0f, 0.0f, 0.0f);
		mesh.Extent = Vector3(0.5f, 0.5f, 0.5f);
		return mesh;
	}

	// The largest distance any corner of the mesh's own box moves between the two
	// matrices, in metres.
	//
	// **Corners rather than the origin, because the origin is exact.** Position
	// is still a full float and the rotation error only shows up multiplied by
	// how far a point is from the pivot, so measuring at the centre of a part
	// would report zero for a body whose ends had visibly sheared.
	float WorstCornerDrift(const glm::mat4 &reference, const glm::mat4 &packed, const MeshEntry &mesh) {
		float worst = 0.0f;
		for (int corner = 0; corner < 8; corner++) {
			const glm::vec4 at{
				(corner & 1) != 0 ? mesh.Extent.X : -mesh.Extent.X,
				(corner & 2) != 0 ? mesh.Extent.Y : -mesh.Extent.Y,
				(corner & 4) != 0 ? mesh.Extent.Z : -mesh.Extent.Z,
				1.0f,
			};
			worst = std::max(worst, glm::length(glm::vec3(reference * at) - glm::vec3(packed * at)));
		}
		return worst;
	}

	// A rotation from three angles, so a case can sweep orientations without
	// depending on a random device.
	glm::quat RotationAt(float yaw, float pitch, float roll) {
		return glm::quat(glm::vec3{pitch, yaw, roll});
	}

	DrawInstance PartAt(const glm::quat &rotation, const Vector3 &position, float half) {
		DrawInstance instance;
		instance.Frame = CFrame(position, rotation);
		instance.HalfExtent = Vector3(half, half, half);
		return instance;
	}
}

TEST_CASE(
	"rotation words carry full float xyzw, normalised, with exact identity and quarter turns",
	"[render][instancepacking]"
) {
	// The identity is what a still scene lives on: most parts are axis-aligned,
	// so it must round-trip bit-exactly. Its words are also the default row's.
	const auto identity = PackRotation(glm::quat{1, 0, 0, 0});
	const engine::render::PackedRotation fresh;
	for (size_t index = 0; index < 4; ++index)
		CHECK(identity.Words[index] == fresh.Words[index]);
	CHECK(identity.Words[0] == 0);
	CHECK(identity.Words[1] == 0);
	CHECK(identity.Words[2] == 0);
	CHECK(identity.Words[3] == 0x3F800000u);
	const glm::quat unpacked = UnpackRotation(identity);
	CHECK(unpacked.w == 1.0f);
	CHECK(unpacked.x == 0.0f);
	CHECK(unpacked.y == 0.0f);
	CHECK(unpacked.z == 0.0f);

	// Words are the float bits of x, y, z, w in that order.
	const engine::render::PackedRotation packed{{0x3F000000u, 0xBF000000u, 0x3F000000u, 0x3F000000u}};
	const auto decoded = UnpackRotation(packed);
	CHECK(decoded.x == .5f);
	CHECK(decoded.y == -.5f);
	CHECK(decoded.z == .5f);
	CHECK(decoded.w == .5f);
	const auto encoded = PackRotation(glm::quat{.5f, .5f, -.5f, .5f});
	for (size_t index = 0; index < 4; ++index)
		CHECK(encoded.Words[index] == packed.Words[index]);

	const glm::quat quarter = RotationAt(1.5707963f, 0.0f, 0.0f);
	const glm::quat quarterBack = UnpackRotation(PackRotation(quarter));
	CHECK(
		glm::length(
			glm::vec3(quarterBack.x, quarterBack.y, quarterBack.z) -
			glm::vec3(quarter.x, quarter.y, quarter.z)
		) < 1e-4f
	);

	// An over-long rotation is normalised rather than carried: the shader
	// assumes a unit quaternion, so one twice as long would draw the geometry
	// four times the size.
	CHECK(UnpackRotation(PackRotation(glm::quat{2.0f, 0.0f, 0.0f, 0.0f})).w == Approx(1.0f));
	// A zero-length or non-finite rotation is a caller who never set one. It
	// packs as the identity rather than as NaN, which would take the whole draw
	// list with it.
	const glm::quat fallback = UnpackRotation(PackRotation(glm::quat{0.0f, 0.0f, 0.0f, 0.0f}));
	CHECK(fallback.w == Approx(1.0f));
	CHECK(std::isfinite(fallback.x));
	for (const float invalid :
		 {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
		const auto words = PackRotation(glm::quat{1, invalid, 0, 0});
		CHECK(words.Words[0] == 0);
		CHECK(words.Words[1] == 0u);
		CHECK(words.Words[2] == 0u);
		CHECK(words.Words[3] == 0x3F800000u);
	}
	// Normalising the largest finite components must not overflow to infinity.
	const float huge = std::numeric_limits<float>::max();
	const auto large = UnpackRotation(PackRotation(glm::quat{huge, huge, huge, huge}));
	CHECK(large.w == Approx(.5).margin(2e-6));
	CHECK(large.x == Approx(.5).margin(2e-6));
}

TEST_CASE(
	"float rotations keep thirty micrometre error at a hundred metre radius", "[render][instancepacking]"
) {
	double worst = 0;
	const glm::dvec3 point = glm::normalize(glm::dvec3{2, -3, 5}) * 100.0;
	for (int index = 0; index < 4096; ++index) {
		const double phase = index * 0.371;
		const glm::dvec3 axis = glm::normalize(
			glm::dvec3{std::sin(phase * .73), std::cos(phase * .31), std::sin(phase * .57) + .2}
		);
		const double angle = phase * .91;
		const double sine = std::sin(angle * .5);
		const glm::quat input{
			float(std::cos(angle * .5)), float(axis.x * sine), float(axis.y * sine), float(axis.z * sine)
		};
		const auto decoded = UnpackRotation(PackRotation(input));
		// Rodrigues in double uses the original axis/angle, never the packer's
		// reconstruction or its model-matrix helper.
		const auto reference = point * std::cos(angle) + glm::cross(axis, point) * std::sin(angle) +
							   axis * glm::dot(axis, point) * (1 - std::cos(angle));
		const auto actual = glm::dquat(decoded) * point;
		worst = std::max(worst, glm::length(actual - reference));
		CHECK(std::abs(glm::length(actual) - 100.0) < 0.0001);
		const auto negated = UnpackRotation(PackRotation(-input));
		CHECK(glm::length(glm::dquat(negated) * point - actual) < 1e-10);
	}
	INFO("maximum drift at 100 metre radius: " << worst);
	CHECK(worst < 0.00003);
	static_assert(sizeof(engine::render::PackedRotation) == 16);
}

TEST_CASE("a packed part draws within a tenth of a millimetre per metre", "[render][instancepacking]") {
	// This path includes float world translation, whose precision can dominate
	// small parts far from the origin. The double oracle below isolates rotation.
	const MeshEntry mesh = UnitMesh();
	float worstRelative = 0.0f;

	for (int step = 0; step < 512; step++) {
		const float t = static_cast<float>(step);
		const glm::quat rotation = RotationAt(t * 0.37f, t * 0.11f, t * 0.53f);

		for (const float half : {0.5f, 4.0f, 20.0f}) {
			const DrawInstance instance = PartAt(rotation, Vector3(13.0f, -7.5f, 210.0f), half);
			const GpuInstance packed = ToGpu(instance, mesh);

			const float drift = WorstCornerDrift(ReferenceModel(instance, mesh), ModelMatrixOf(packed), mesh);

			// The radius the drift is measured against: how far a corner of this
			// part is from its own pivot.
			const float radius = std::sqrt(3.0f) * half;
			worstRelative = std::max(worstRelative, drift / radius);
		}
	}

	INFO("worst corner drift per metre of radius: " << worstRelative);
	CHECK(worstRelative < 1.0e-4f);
}

TEST_CASE(
	"a part is stretched into its own box, with flat, mirrored and tiny axes kept",
	"[render][instancepacking]"
) {
	// `MeshPart.Size` semantics: the mesh's own box maps exactly onto the part's,
	// so a mesh authored twenty units tall and one at unit scale fill the same part.
	MeshEntry tall = UnitMesh();
	tall.Extent = Vector3(0.5f, 10.0f, 0.5f);
	DrawInstance instance;
	instance.HalfExtent = Vector3(1.0f, 3.0f, 1.0f);
	const GpuInstance stretched = ToGpu(instance, tall);
	CHECK(stretched.Scale.x == Approx(2.0f));
	CHECK(stretched.Scale.y == Approx(0.3f));
	CHECK(stretched.Scale.z == Approx(2.0f));
	const glm::vec3 corner =
		glm::vec3(ModelMatrixOf(stretched) * glm::vec4(tall.Extent.X, tall.Extent.Y, tall.Extent.Z, 1.0f));
	CHECK(corner.x == Approx(1.0f));
	CHECK(corner.y == Approx(3.0f));
	CHECK(corner.z == Approx(1.0f));

	// A flat mesh (the built-in plane has zero Y extent) would divide by zero;
	// a zero-thickness axis scales by `HalfExtent * 2` instead.
	MeshEntry flat = UnitMesh();
	flat.Extent = Vector3(0.5f, 0.0f, 0.5f);
	instance.HalfExtent = Vector3(2.0f, 1.5f, 2.0f);
	const GpuInstance plane = ToGpu(instance, flat);
	CHECK(plane.Scale.x == Approx(4.0f));
	CHECK(plane.Scale.y == Approx(3.0f));
	CHECK(std::isfinite(plane.Scale.y));

	// A negative half-extent is a part flipped on an axis. Scale is a plain
	// float so it carries the sign: the corner at the mesh's +X lands at -X.
	instance.HalfExtent = Vector3(-2.0f, 3.0f, 1.0f);
	const GpuInstance mirrored = ToGpu(instance, UnitMesh());
	CHECK(mirrored.Scale.x == Approx(-4.0f));
	CHECK(mirrored.Scale.y == Approx(6.0f));
	const glm::vec3 flipped = glm::vec3(ModelMatrixOf(mirrored) * glm::vec4(0.5f, 0.5f, 0.5f, 1.0f));
	CHECK(flipped.x == Approx(-2.0f));
	CHECK(flipped.y == Approx(3.0f));

	// A millimetre detail part survives as well as a baseplate does.
	instance.HalfExtent = Vector3(0.0005f, 0.0005f, 0.0005f);
	const GpuInstance tiny = ToGpu(instance, UnitMesh());
	CHECK(tiny.Scale.x == Approx(0.001f));
	CHECK(tiny.Scale.x > 0.0f);
}

TEST_CASE(
	"packed position is the part position less the centre through the uploaded rotation",
	"[render][instancepacking]"
) {
	// A mesh authored off its own origin is pulled back by subtracting the
	// rotated, scaled centre, and that rotation has to be the unpacked one
	// because it is what the shader rotates the geometry by. The mesh's own
	// centre then lands on the part's position.
	MeshEntry offset = UnitMesh();
	offset.Centre = Vector3(6.0f, -2.0f, 3.0f);
	const GpuInstance corrected =
		ToGpu(PartAt(RotationAt(0.6f, 1.1f, -0.4f), Vector3(40.0f, 5.0f, -18.0f), 2.0f), offset);
	const glm::vec3 centre = glm::vec3(
		ModelMatrixOf(corrected) * glm::vec4(offset.Centre.X, offset.Centre.Y, offset.Centre.Z, 1.0f)
	);
	CHECK(centre.x == Approx(40.0f).margin(1e-4));
	CHECK(centre.y == Approx(5.0f).margin(1e-4));
	CHECK(centre.z == Approx(-18.0f).margin(1e-4));

	// The correction is bit-exact against that formula for signed zeros, far
	// positions, mirrored and non-finite extents, and non-finite positions.
	const float infinity = std::numeric_limits<float>::infinity();
	const float nan = std::numeric_limits<float>::quiet_NaN();
	for (int step = 0; step < 8; ++step) {
		for (const Vector3 position :
			 {Vector3{13, -7, 21},
			  Vector3{20000.0f, -15000.0f, 8192.5f},
			  Vector3{0, -0.0f, 1},
			  Vector3{-0.0f, 0, -0.0f},
			  Vector3{infinity, 1, 2},
			  Vector3{nan, 1, 2}}) {
			for (const Vector3 half :
				 {Vector3{1, 2, 3},
				  Vector3{-1, -2, 3},
				  Vector3{0, -0.0f, 1},
				  Vector3{infinity, 1, 2},
				  Vector3{nan, 1, 2}}) {
				DrawInstance instance =
					PartAt(RotationAt(step * .37f, step * .11f, step * .53f), position, 1);
				instance.HalfExtent = half;
				for (const Vector3 meshCentre :
					 {Vector3{0, 0, 0}, Vector3{-0.0f, 0, -0.0f}, Vector3{6, -2, 3}}) {
					MeshEntry mesh = UnitMesh();
					mesh.Centre = meshCentre;
					const GpuInstance packed = ToGpu(instance, mesh);
					const glm::vec3 expected =
						glm::vec3{position.X, position.Y, position.Z} -
						UnpackRotation(packed.Rotation) *
							(packed.Scale * glm::vec3{meshCentre.X, meshCentre.Y, meshCentre.Z});
					for (int axis = 0; axis < 3; ++axis)
						CHECK(
							std::bit_cast<uint32_t>(packed.Position[axis]) ==
							std::bit_cast<uint32_t>(expected[axis])
						);
				}
			}
		}
	}
}

TEST_CASE(
	"colour, alpha, appearance and feature words pack within one code in shader order",
	"[render][instancepacking]"
) {
	// Eight bits a channel matches the eight-bit swapchain the value reaches
	// through the blend, so one code (1/255) is the target's own step.
	constexpr float CODE = 1.0f / 255.0f;
	for (const glm::vec4 colour :
		 {glm::vec4{0.0f, 0.0f, 0.0f, 0.0f},
		  glm::vec4{1.0f, 1.0f, 1.0f, 1.0f},
		  glm::vec4{0.25f, 0.5f, 0.75f, 0.125f},
		  glm::vec4{0.9f, 0.1f, 0.4f, 0.6f}}) {
		const glm::vec4 back = UnpackColour(PackColour(colour));
		CHECK(back.r == Approx(colour.r).margin(CODE));
		CHECK(back.g == Approx(colour.g).margin(CODE));
		CHECK(back.b == Approx(colour.b).margin(CODE));
		CHECK(back.a == Approx(colour.a).margin(CODE));
	}
	// Red in the low byte, alpha in the high one: the order `unpackUnorm4x8`
	// reads and `instance.glsl` depends on. A channel swap would pass every
	// margin check above.
	CHECK(PackColour(glm::vec4{1.0f, 0.0f, 0.0f, 0.0f}) == 0x000000FFu);
	CHECK(PackColour(glm::vec4{0.0f, 0.0f, 0.0f, 1.0f}) == 0xFF000000u);
	// An overdriven tint saturates rather than wrapping to black.
	CHECK(UnpackColour(PackColour(glm::vec4{2.0f, -1.0f, 0.5f, 1.0f})).r == Approx(1.0f));
	CHECK(UnpackColour(PackColour(glm::vec4{2.0f, -1.0f, 0.5f, 1.0f})).g == Approx(0.0f));

	// `Transparency` is the complement of shader alpha. An opaque part packs to
	// full alpha exactly, or every part would take the blended path.
	DrawInstance opaque;
	opaque.Tint = Color3(1.0f, 1.0f, 1.0f);
	opaque.Transparency = 0.0f;
	CHECK(UnpackColour(ToGpu(opaque, UnitMesh()).Colour).a == Approx(1.0f));
	DrawInstance ghost;
	ghost.Transparency = 0.75f;
	CHECK(UnpackColour(ToGpu(ghost, UnitMesh()).Colour).a == Approx(0.25f).margin(CODE));

	// Alpha mode and cutoff share one word, the cutoff clamped to [0, 1].
	const uint32_t clipped = PackAppearance(engine::scene::AlphaMode::Transparency, 0.5f);
	CHECK((clipped & 0xFFu) == 1u);
	CHECK(((clipped >> 8u) & 0xFFu) == 128u);
	CHECK(UnpackAlphaMode(clipped) == engine::scene::AlphaMode::Transparency);
	CHECK(UnpackAlphaCutoff(clipped) == Approx(0.5f).margin(CODE));
	CHECK(UnpackAlphaCutoff(PackAppearance(engine::scene::AlphaMode::Opaque, -2.0f)) == 0.0f);
	CHECK(UnpackAlphaCutoff(PackAppearance(engine::scene::AlphaMode::TintMask, 2.0f)) == 1.0f);
	CHECK(UnpackAlphaMode(0xFFu) == engine::scene::AlphaMode::Opaque);

	DrawInstance instance;
	instance.Alpha = engine::scene::AlphaMode::Transparency;
	instance.AlphaCutoff = 0.25f;
	instance.Resample = engine::scene::SurfaceResampleMode::Pixelated;
	instance.Effect = engine::scene::SurfaceEffect::Swirl;
	instance.SurfaceColour = {0.2f, 0.4f, 0.8f};
	instance.EmissiveTint = {1.0f, 0.25f, 0.1f};
	instance.EmissiveStrength = 4.0f;
	// Only defined feature bits reach the row; unknown high bits are dropped.
	instance.RenderFeatures.Enable = engine::scene::FeatureBit(engine::scene::RenderFeature::Emission) |
									 engine::scene::FeatureBit(engine::scene::RenderFeature::PostProcessing) |
									 (1u << 31u);
	instance.RenderFeatures.Disable =
		engine::scene::FeatureBit(engine::scene::RenderFeature::Shadows) | (1u << 30u);
	const GpuInstance row = ToGpu(instance, UnitMesh());
	CHECK(UnpackAlphaMode(row.Appearance) == instance.Alpha);
	CHECK(UnpackAlphaCutoff(row.Appearance) == Approx(instance.AlphaCutoff).margin(CODE));
	CHECK(UnpackResampleMode(row.Appearance) == instance.Resample);
	// The grade rides above the other three, where the shaders read it.
	CHECK(engine::render::UnpackSurfaceEffect(row.Appearance) == instance.Effect);
	const glm::vec4 surface = UnpackColour(row.SurfaceColour);
	CHECK(surface.r == Approx(instance.SurfaceColour.R).margin(CODE));
	CHECK(surface.g == Approx(instance.SurfaceColour.G).margin(CODE));
	CHECK(surface.b == Approx(instance.SurfaceColour.B).margin(CODE));
	const glm::vec4 emission = UnpackColour(row.Emission);
	CHECK(emission.r == Approx(instance.EmissiveTint.R).margin(CODE));
	CHECK(emission.g == Approx(instance.EmissiveTint.G).margin(CODE));
	CHECK(emission.b == Approx(instance.EmissiveTint.B).margin(CODE));
	CHECK(emission.a * 16.0f == Approx(instance.EmissiveStrength).margin(16.0f * CODE));
	CHECK(
		row.FeatureEnable == (engine::scene::FeatureBit(engine::scene::RenderFeature::Emission) |
							  engine::scene::FeatureBit(engine::scene::RenderFeature::PostProcessing))
	);
	CHECK(row.FeatureDisable == engine::scene::FeatureBit(engine::scene::RenderFeature::Shadows));
}

TEST_CASE("the instance row matches four shader vectors", "[render][instancepacking]") {
	static_assert(sizeof(GpuInstance) == 80);
	static_assert(alignof(GpuInstance) == 16);
	CHECK(sizeof(GpuInstance) / sizeof(uint32_t) == engine::render::GPU_INSTANCE_WORDS);
	CHECK(offsetof(GpuInstance, Position) == 0);
	CHECK(offsetof(GpuInstance, Colour) == 12);
	CHECK(offsetof(GpuInstance, Rotation) == 16);
	CHECK(offsetof(GpuInstance, Scale) == 32);
	CHECK(offsetof(GpuInstance, Appearance) == 44);
	CHECK(offsetof(GpuInstance, SurfaceColour) == 48);
	CHECK(offsetof(GpuInstance, Emission) == 52);
	CHECK(offsetof(GpuInstance, FeatureEnable) == 56);
	CHECK(offsetof(GpuInstance, FeatureDisable) == 60);
	const GpuInstance fresh;
	CHECK(fresh.FeatureEnable == 0);
	CHECK(fresh.FeatureDisable == 0);
	CHECK(engine::render::GPU_JOINT_WORDS == 3 + sizeof(fresh.Rotation) / sizeof(uint32_t));
}

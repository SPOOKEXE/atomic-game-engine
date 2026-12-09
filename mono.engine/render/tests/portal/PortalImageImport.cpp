#include "../RenderFixture.hpp"
#include "PortalRendererTerminalTrace.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/portal/PortalImageImport.hpp>
#include <engine/render/portal/PortalImageQueue.hpp>
#include <engine/testing/Suite.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <iostream>

TEST_SUITE_ID("engine.render.portalimageimport")
TEST_DEPENDS("engine.render.imagecomparison")
TEST_DEPENDS("engine.render.portalexchange")

namespace {
	uint8_t DisplayCode(engine::render::Renderer &renderer, double radiance);
}

// Whole-eye images fill the viewport and reject a different owner.
static void CheckWholeEyeImages(engine::render::test::FixtureDevice &fixture) {
	using namespace engine;
	const auto document = graph::DefaultEyeDocument();
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(core::Name("eye-test"), pipeline));
	render::PortalImageBinding binding;
	binding.World = 7;
	binding.WorldName = core::Name("source");
	binding.Portal = core::Name("player-eye");
	binding.Expected = {1, "player-eye", 2, 3};
	binding.ExpectedProjection = render::PortalImageProjection::Eye;
	render::PortalImageReply reply;
	reply.Key = binding.Expected;
	reply.Status = render::PortalImageStatus::Ok;
	reply.Width = reply.Height = 1;
	reply.RowStride = 8;
	reply.Pixels = {
		std::byte{0},
		std::byte{0x40},
		std::byte{0},
		std::byte{0},
		std::byte{0},
		std::byte{0},
		std::byte{0},
		std::byte{0x3c}
	};
	reply.PixelHash = assets::Hasher::Of(reply.Pixels);
	render::View view;
	view.World = binding.World;
	view.WorldName = binding.WorldName;
	view.EyeImageKey = binding.Portal;
	view.EyeImage = render::QueuePortalImage(fixture.Render, binding, std::move(reply));
	REQUIRE(view.EyeImage != 0);
	view.Pipeline = core::Name("eye-test");
	render::SceneTarget target{17, 11};
	view.Target = &target;
	render::OverlayImage overlay;
	const int expected = DisplayCode(fixture.Render, 2);
	const auto owned = view;
	for (int mismatch : {0, 1, 2, 3, 4, 5, 0}) {
		view = owned;
		if (mismatch == 1) view.WorldName = core::Name("another-world");
		if (mismatch == 2) view.World++;
		if (mismatch == 3) view.Slot++;
		if (mismatch == 4) view.EyeImageKey = core::Name("another-eye");
		if (mismatch == 5) view.EyeImage++;
		CAPTURE(mismatch);
		(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto image = render::test::CapturePresentationResource(
			fixture.Render, core::Name("composed-image"), view.Slot, 17, 11
		);
		for (const auto &[x, y] : {std::pair{0, 0}, std::pair{8, 5}, std::pair{16, 10}}) {
			const auto *pixel = image.Bytes.data() + y * image.RowStrideBytes + x * 4;
			CHECK(std::abs(std::to_integer<int>(pixel[0]) - (mismatch ? 0 : expected)) <= 2);
			CHECK(pixel[1] == std::byte{0});
			CHECK(pixel[2] == std::byte{0});
		}
	}
}

namespace {
	using namespace engine;
	using namespace engine::render::test;
	constexpr uint32_t IMAGE_SIZE = 32;

	// All source channels are exactly representable binary16 radiance.
	constexpr std::array<std::array<uint16_t, 4>, 4> HALF_COLOURS{{
		{0x3800, 0x2c00, 0x2800, 0x3c00},
		{0x2800, 0x3800, 0x2c00, 0x3c00},
		{0x2800, 0x2c00, 0x3800, 0x3c00},
		{0x3800, 0x3800, 0x2800, 0x3c00},
	}};
	render::PortalImageReply Image(const render::PortalExchangeKey &key) {
		render::PortalImageReply reply;
		reply.Key = key;
		reply.Status = render::PortalImageStatus::Ok;
		reply.Width = reply.Height = IMAGE_SIZE;
		reply.RowStride = IMAGE_SIZE * 8;
		reply.Pixels.resize(IMAGE_SIZE * IMAGE_SIZE * 8);
		for (uint32_t y = 0; y < IMAGE_SIZE; y++) {
			for (uint32_t x = 0; x < IMAGE_SIZE; x++) {
				const auto &colour =
					HALF_COLOURS[(y >= IMAGE_SIZE / 2 ? 2 : 0) + (x >= IMAGE_SIZE / 2 ? 1 : 0)];
				for (size_t channel = 0; channel < 4; channel++) {
					const size_t at = (size_t(y) * IMAGE_SIZE + x) * 8 + channel * 2;
					reply.Pixels[at] = std::byte(colour[channel] & 255);
					reply.Pixels[at + 1] = std::byte(colour[channel] >> 8);
				}
			}
		}
		reply.PixelHash = assets::Hasher::Of(reply.Pixels);
		return reply;
	}

	uint8_t DisplayCode(render::Renderer &renderer, double radiance) {
		const double aces = (radiance * (2.51 * radiance + .03)) / (radiance * (2.43 * radiance + .59) + .14);
		return PresentationColourCode(renderer, std::pow(aces, 1 / 2.2));
	}

}

// Portal image admission bounds owned pixels and validates the complete binding.
static void CheckAdmissionBounds(FixtureDevice &fixture) {
#if ENGINE_ASSERTS_ENABLED
	render::test_support::PortalRendererTerminalTrace terminals(fixture.Render);
#endif
	render::PortalImageBinding binding;
	binding.World = 940;
	binding.WorldName = core::Name("import.admission");
	binding.Portal = core::Name("import.admission.entrance");
	binding.Expected = {1, "import.admission.entrance", 1, 1};
	for (const int malformed : {0, 1, 2, 3, 4, 5}) {
		auto reply = Image(binding.Expected);
		if (malformed == 0) {
			reply.Pixels[1] = std::byte{0x7c};
			reply.PixelHash = assets::Hasher::Of(reply.Pixels);
		}
		if (malformed == 1) {
			reply.Pixels[0] ^= std::byte{1};
		}
		if (malformed == 2) {
			reply.RowStride += 8;
		}
		if (malformed == 3) {
			reply.Width = render::MAX_PORTAL_IMAGE_EXTENT + 1;
		}
		if (malformed == 4) {
			reply.Scope = render::PortalImageScope::OpaqueLighting;
		}
		if (malformed == 5) {
			reply.Pixels.reserve(render::MAX_IMPORTED_PORTAL_STAGING_BYTES + 1);
		}
		CHECK(render::QueuePortalImage(fixture.Render, binding, std::move(reply)) == 0);
	}
	CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
	std::vector<uint64_t> handles;
	for (size_t index = 0; index < render::MAX_IMPORTED_PORTAL_IMAGES; index++) {
		binding.Portal = core::Name("import.admission." + std::to_string(index));
		binding.Expected.PortalKey = binding.Portal.Text();
		auto reply = Image(binding.Expected);
		const uint64_t handle = render::QueuePortalImage(fixture.Render, binding, std::move(reply));
		REQUIRE(handle != 0);
		handles.push_back(handle);
	}
	const auto full = render::PortalImageUsage(fixture.Render);
	CHECK(full.Images == render::MAX_IMPORTED_PORTAL_IMAGES);
	CHECK(full.PendingCpuBytes == render::MAX_IMPORTED_PORTAL_IMAGES * IMAGE_SIZE * IMAGE_SIZE * 8);
	CHECK(full.TextureBytes == 0);
	CHECK(full.StagingBytes == 0);
	CHECK(full.Uploads == 0);
	binding.Portal = core::Name("import.admission.over-limit");
	binding.Expected.PortalKey = binding.Portal.Text();
	auto reply = Image(binding.Expected);
	CHECK(render::QueuePortalImage(fixture.Render, binding, std::move(reply)) == 0);
	fixture.Render.ForgetWorld(binding.World, binding.WorldName);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
	CHECK(render::PortalImageUsage(fixture.Render).PendingCpuBytes == 0);
#if ENGINE_ASSERTS_ENABLED
	for (const uint64_t handle : handles)
		CHECK(
			terminals.AppliedCount(
				render::test_support::PortalRendererTerminalKind::ReleasePortalImport, handle
			) == 1
		);
#endif
}

// Portal image shutdown retires the remaining import once.
static void CheckShutdownRetiresOnce(FixtureDevice &fixture) {
#if ENGINE_ASSERTS_ENABLED
	render::test_support::PortalRendererTerminalTrace terminals(fixture.Render);
#endif
	render::PortalImageBinding binding;
	binding.World = 941;
	binding.WorldName = core::Name("import.shutdown");
	binding.Portal = core::Name("Door");
	binding.Expected = {1, "Door", 1, 1};
	const uint64_t handle = render::QueuePortalImage(fixture.Render, binding, Image(binding.Expected));
	REQUIRE(handle != 0);
	fixture.Render.Shutdown();
	CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
#if ENGINE_ASSERTS_ENABLED
	CHECK(
		terminals.AppliedCount(
			render::test_support::PortalRendererTerminalKind::ReleasePortalImport, handle
		) == 1
	);
#endif
	fixture.Render.Shutdown();
#if ENGINE_ASSERTS_ENABLED
	CHECK(
		terminals.Count(render::test_support::PortalRendererTerminalKind::ReleasePortalImport, handle) == 1
	);
#endif
}

TEST_CASE(
	"portal image imports admit bounded owned pixels and retire once",
	"[render][gpu][portal-import][eye-image][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	// Admission ends with no imports and shutdown ends the renderer, so whole-eye runs between them.
	CheckAdmissionBounds(fixture);
	CheckWholeEyeImages(fixture);
	CheckShutdownRetiresOnce(fixture);
}

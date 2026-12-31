// Real-device proof that authored mesh LOD choice stays on the GPU.

#include "../RenderFixture.hpp"
#include "resources/BuiltInShaders.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/core/Name.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/SceneLight.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_gpu.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.lodgpu")
TEST_DEPENDS("engine.graph.pipelinedocument")

namespace {
	using namespace engine;
	using namespace engine::render::test;

	assets::MeshData Quad() {
		assets::MeshData mesh;
		mesh.Vertices = {
			{{-0.5f, -0.5f, 0}, {0, 0, 1}, {0, 1}},
			{{0.5f, -0.5f, 0}, {0, 0, 1}, {1, 1}},
			{{0.5f, 0.5f, 0}, {0, 0, 1}, {1, 0}},
			{{-0.5f, 0.5f, 0}, {0, 0, 1}, {0, 0}},
		};
		mesh.Indices = {0, 1, 2, 0, 2, 3};
		mesh.ComputeBounds();
		return mesh;
	}

	assets::MeshData Triangle() {
		assets::MeshData mesh;
		mesh.Vertices = {
			{{-0.5f, -0.5f, 0}, {0, 0, 1}, {0, 1}},
			{{0.5f, -0.5f, 0}, {0, 0, 1}, {1, 1}},
			{{-0.5f, 0.5f, 0}, {0, 0, 1}, {0, 0}},
		};
		mesh.Indices = {0, 1, 2};
		mesh.ComputeBounds();
		return mesh;
	}

	assets::MeshData DiagonalBand(float width) {
		assets::MeshData mesh;
		mesh.Vertices = {
			{{-0.5f, -0.5f, 0}, {0, 0, 1}, {0, 1}},
			{{-0.5f + width, -0.5f, 0}, {0, 0, 1}, {1, 1}},
			{{0.5f, 0.5f, 0}, {0, 0, 1}, {1, 0}},
			{{0.5f - width, 0.5f, 0}, {0, 0, 1}, {0, 0}},
		};
		mesh.Indices = {0, 1, 2, 0, 2, 3};
		mesh.ComputeBounds();
		return mesh;
	}

	struct SpirvSelectionLayout {
		std::array<uint32_t, 6> Offsets{};
		uint32_t Stride = 0;
		bool Found = false;
	};

	// The test follows descriptor set zero, binding zero from staged compiler output.
	SpirvSelectionLayout ReflectSelectionLayout(std::span<const uint32_t> words) {
		if (words.size() < 5) return {};
		if (words[0] != 0x07230203u) return {};

		std::unordered_map<uint32_t, uint32_t> bindings, sets, pointerPointees, arrayElements, arrayStrides;
		std::unordered_map<uint32_t, std::vector<uint32_t>> structMembers;
		std::unordered_map<uint64_t, uint32_t> memberOffsets;
		std::vector<std::pair<uint32_t, uint32_t>> variables;
		for (size_t at = 5; at < words.size();) {
			const uint32_t wordCount = words[at] >> 16;
			const uint32_t opcode = words[at] & 0xFFFFu;
			if (wordCount == 0 || at + wordCount > words.size()) return {};
			const uint32_t *const operands = words.data() + at + 1;
			const uint32_t operandCount = wordCount - 1;
			switch (opcode) {
			case 71: // OpDecorate
				if (operandCount >= 3 && operands[1] == 33) bindings[operands[0]] = operands[2];
				if (operandCount >= 3 && operands[1] == 34) sets[operands[0]] = operands[2];
				if (operandCount >= 3 && operands[1] == 6) arrayStrides[operands[0]] = operands[2];
				break;
			case 72: // OpMemberDecorate
				if (operandCount >= 4 && operands[2] == 35) {
					memberOffsets[(static_cast<uint64_t>(operands[0]) << 32) | operands[1]] = operands[3];
				}
				break;
			case 29: // OpTypeRuntimeArray
				if (operandCount >= 2) arrayElements[operands[0]] = operands[1];
				break;
			case 30: // OpTypeStruct
				if (operandCount >= 1) structMembers[operands[0]] = {operands + 1, operands + operandCount};
				break;
			case 32: // OpTypePointer
				if (operandCount >= 3) pointerPointees[operands[0]] = operands[2];
				break;
			case 59: // OpVariable
				if (operandCount >= 2) variables.emplace_back(operands[1], operands[0]);
				break;
			default:
				break;
			}
			at += wordCount;
		}

		for (const auto &[variable, pointer] : variables) {
			const auto binding = bindings.find(variable);
			const auto set = sets.find(variable);
			if (binding == bindings.end() || set == sets.end() || binding->second != 0 || set->second != 0) {
				continue;
			}
			const auto buffer = pointerPointees.find(pointer);
			if (buffer == pointerPointees.end()) continue;
			const auto rows = structMembers.find(buffer->second);
			if (rows == structMembers.end() || rows->second.size() != 1) continue;
			const auto element = arrayElements.find(rows->second[0]);
			if (element == arrayElements.end()) continue;
			const auto selection = structMembers.find(element->second);
			const auto stride = arrayStrides.find(rows->second[0]);
			if (selection == structMembers.end() || selection->second.size() != 6 ||
				stride == arrayStrides.end())
				continue;
			SpirvSelectionLayout result;
			result.Stride = stride->second;
			for (uint32_t member = 0; member < result.Offsets.size(); ++member) {
				const auto offset =
					memberOffsets.find((static_cast<uint64_t>(element->second) << 32) | member);
				if (offset == memberOffsets.end()) return {};
				result.Offsets[member] = offset->second;
			}
			result.Found = true;
			return result;
		}
		return {};
	}

	graph::PipelineDocument KeepAlbedo(render::Renderer &renderer) {
		graph::PipelineDocument document = graph::DefaultPbrDocument();
		const core::Name kind("lod-test-boundary");
		graph::NodeKindSpec boundary;
		boundary.Kind = kind;
		boundary.Scope = graph::NodeScope::Frame;
		boundary.Queue = graph::ExecutionQueue::Cpu;
		boundary.Category = graph::NodeCategory::Output;
		boundary.Inputs.push_back({.Name = core::Name("albedo"), .Kind = graph::ResourceKind::Texture});
		REQUIRE(graph::RegisterNodeKind(std::move(boundary)));
		REQUIRE(renderer.InstallNodeHandler(kind, [](const graph::RunContext &) { return true; }));
		document.Record({
			.Kind = graph::EditKind::AddNode,
			.Name = kind,
			.NodeKind = kind,
			.Scope = graph::NodeScope::Frame,
		});
		document.Record({
			.Kind = graph::EditKind::Reads,
			.Target = core::Name("albedo"),
			.Key = core::Name("albedo"),
		});
		graph::RenderGraph graph;
		core::Name offender;
		REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(core::Name("lod.gpu"), graph));
		return document;
	}
}

TEST_CASE("the lod selection shader matches the host row layout", "[render][gpu][lod][.]") {
	const auto program = engine::render::MakeBuiltInShader("lod-select.comp");
	INFO(program->Error);
	REQUIRE_FALSE(program->Failed);
	const SpirvSelectionLayout layout = ReflectSelectionLayout(program->SpirV);
	REQUIRE(layout.Found);
	CHECK(layout.Stride == 96);
	const std::array<uint32_t, 6> expectedOffsets = {0, 16, 32, 48, 64, 80};
	CHECK(layout.Offsets == expectedOffsets);
}

// One device draws each LOD scene in turn; each uses its own meshes and world.
TEST_CASE("gpu LOD selection picks authored pages on the device", "[render][gpu][lod][.]") {
	using namespace engine;
	using namespace engine::render::test;

	FixtureDevice fixture;
	fixture.Initialise();
	KeepAlbedo(fixture.Render);

	// Projected area selects an authored level, and distance floors coarsen it.
	{
		const std::array names = {
			core::Name("lod.quad"),
			core::Name("lod.triangle.1"),
			core::Name("lod.triangle.2"),
			core::Name("lod.triangle.3"),
		};
		REQUIRE(fixture.Render.AddMesh(names[0], Quad()));
		for (size_t level = 1; level < names.size(); ++level) {
			REQUIRE(fixture.Render.AddMesh(names[level], Triangle()));
		}

		scene::DrawInstance instance;
		instance.Source = 1;
		instance.Frame.Position = {0.0f, 0.0f, -4.0f};
		instance.HalfExtent = {1.0f, 1.0f, 0.01f};
		instance.Tint = {1.0f, 0.0f, 0.0f};
		instance.Mesh = names[0];
		instance.LodStrategyMode = scene::LodStrategy::Authored;
		instance.LodLevels = 4;
		for (size_t level = 1; level < names.size(); ++level) {
			instance.LodMeshes[level - 1] = names[level];
		}

		render::SceneTarget target{65, 65};
		render::View view;
		view.World = 944;
		view.WorldName = core::Name("lod.gpu.world");
		view.Pipeline = core::Name("lod.gpu");
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.5707963267948966f;
		view.Camera.NearPlane = 0.25f;
		view.Camera.FarPlane = 32.0f;
		view.Instances = std::span(&instance, 1);
		render::OverlayImage overlay;

		instance.LodTargetQuadArea = 1.0f;
		const auto detailedFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(detailedFrame.Ran(core::Name("select-lod")));
		const CapturedImage detailed = CaptureResource(
			fixture.Render,
			core::Name("albedo"),
			view.Slot,
			target.Width,
			target.Height,
			ImageFormat::Rgba8Unorm
		);

		instance.LodTargetQuadArea = 1'000'000.0f;
		view.Damage.Objects = true;
		const auto coarseFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(coarseFrame.Ran(core::Name("select-lod")));
		const CapturedImage coarse = CaptureResource(
			fixture.Render,
			core::Name("albedo"),
			view.Slot,
			target.Width,
			target.Height,
			ImageFormat::Rgba8Unorm
		);

		const auto redPixels = [](const CapturedImage &image) {
			size_t count = 0;
			for (uint32_t y = 0; y < image.Height; ++y) {
				for (uint32_t x = 0; x < image.Width; ++x) {
					const size_t offset = y * image.RowStrideBytes + x * 4;
					const auto *pixel = reinterpret_cast<const uint8_t *>(image.Bytes.data() + offset);
					count += pixel[0] > 200 && pixel[1] < 30 && pixel[2] < 30;
				}
			}
			return count;
		};
		const size_t detailedPixels = redPixels(detailed);
		const size_t coarsePixels = redPixels(coarse);
		INFO("detailed red pixels: " << detailedPixels << ", coarse red pixels: " << coarsePixels);
		CHECK(detailedPixels > coarsePixels + 100);
		CHECK(detailedFrame.Triangles > coarseFrame.Triangles);

		// Distance limits are a coarse-level floor. Keep projected area on level
		// zero, then prove the same mesh reaches its last resident page by distance.
		instance.LodTargetQuadArea = 1.0f;
		const uint64_t beforeDefaults = fixture.Render.ResourceRevision();
		fixture.Render.SetMeshLodDefaults({30.0f, 60.0f, 120.0f}, true);
		// A change redraws retained views once; repeating the same values does not.
		CHECK(fixture.Render.ResourceRevision() != beforeDefaults);
		const uint64_t afterDefaults = fixture.Render.ResourceRevision();
		fixture.Render.SetMeshLodDefaults({30.0f, 60.0f, 120.0f}, true);
		CHECK(fixture.Render.ResourceRevision() == afterDefaults);
		view.Damage.Objects = true;
		const auto nearbyFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(nearbyFrame.Ran(core::Name("select-lod")));
		const CapturedImage nearby = CaptureResource(
			fixture.Render,
			core::Name("albedo"),
			view.Slot,
			target.Width,
			target.Height,
			ImageFormat::Rgba8Unorm
		);
		CHECK(redPixels(nearby) == detailedPixels);
		CHECK(nearbyFrame.Triangles == detailedFrame.Triangles);

		fixture.Render.SetMeshLodDefaults({1.0f, 2.0f, 3.0f}, true);
		view.Damage.Objects = true;
		const auto farFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(farFrame.Ran(core::Name("select-lod")));
		const CapturedImage distant = CaptureResource(
			fixture.Render,
			core::Name("albedo"),
			view.Slot,
			target.Width,
			target.Height,
			ImageFormat::Rgba8Unorm
		);
		CHECK(redPixels(distant) == coarsePixels);
		CHECK(farFrame.Triangles == coarseFrame.Triangles);

		fixture.Render.SetMeshLodDefaults({4.2f, 4.3f, 4.4f}, true);
		view.VisibilityFrame = core::CFrame{};
		view.CameraFrame = core::CFrame(core::Vector3{2, 0, 0});
		view.Damage.Objects = true;
		const auto lockedFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(lockedFrame.Ran(core::Name("select-lod")));
		CHECK(lockedFrame.Triangles == nearbyFrame.Triangles);

		view.VisibilityFrame.reset();
		view.Damage.Objects = true;
		const auto unlockedFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(unlockedFrame.Ran(core::Name("select-lod")));
		CHECK(unlockedFrame.Triangles < lockedFrame.Triangles);
	}

	// Each scene starts from the renderer's own distance defaults.
	fixture.Render.SetMeshLodDefaults({-1.0f, -1.0f, -1.0f}, true);

	// Distance inheritance and a rotated part select distinct pages.
	{
		const std::array names = {
			core::Name("lod.lockstep.quad"),
			core::Name("lod.lockstep.triangle"),
			core::Name("lod.lockstep.medium"),
			core::Name("lod.lockstep.narrow"),
		};
		REQUIRE(fixture.Render.AddMesh(names[0], Quad()));
		REQUIRE(fixture.Render.AddMesh(names[1], Triangle()));
		REQUIRE(fixture.Render.AddMesh(names[2], DiagonalBand(0.30f)));
		REQUIRE(fixture.Render.AddMesh(names[3], DiagonalBand(0.10f)));

		scene::DrawInstance instance;
		instance.Source = 1;
		instance.Frame.Position = {0.0f, 0.0f, -4.0f};
		instance.HalfExtent = {1.0f, 1.0f, 0.01f};
		instance.Tint = {1.0f, 0.0f, 0.0f};
		instance.Mesh = names[0];
		instance.LodStrategyMode = scene::LodStrategy::Authored;
		instance.LodLevels = 4;
		instance.LodTargetQuadArea = 1.0f;
		for (size_t level = 1; level < names.size(); ++level) {
			instance.LodMeshes[level - 1] = names[level];
		}

		render::SceneTarget target{65, 65};
		render::View view;
		view.World = 946;
		view.WorldName = core::Name("lod.lockstep.world");
		view.Pipeline = core::Name("lod.gpu");
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.5707963267948966f;
		view.Camera.NearPlane = 0.25f;
		view.Camera.FarPlane = 32.0f;
		view.Instances = std::span(&instance, 1);
		render::OverlayImage overlay;
		const auto render = [&] {
			view.Damage.Objects = true;
			const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(frame.Ran(core::Name("select-lod")));
			return CaptureResource(
				fixture.Render,
				core::Name("albedo"),
				view.Slot,
				target.Width,
				target.Height,
				ImageFormat::Rgba8Unorm
			);
		};
		const auto redPixels = [](const CapturedImage &image) {
			size_t count = 0;
			for (uint32_t y = 0; y < image.Height; ++y) {
				for (uint32_t x = 0; x < image.Width; ++x) {
					const size_t offset = y * image.RowStrideBytes + x * 4;
					const auto *pixel = reinterpret_cast<const uint8_t *>(image.Bytes.data() + offset);
					count += pixel[0] > 200 && pixel[1] < 30 && pixel[2] < 30;
				}
			}
			return count;
		};
		const auto pixelSignature = [](const CapturedImage &image) {
			std::vector<uint32_t> signature;
			signature.reserve(static_cast<size_t>(image.Width) * image.Height);
			for (uint32_t y = 0; y < image.Height; ++y) {
				for (uint32_t x = 0; x < image.Width; ++x) {
					const size_t offset = y * image.RowStrideBytes + x * 4;
					const auto *pixel = reinterpret_cast<const uint8_t *>(image.Bytes.data() + offset);
					signature.push_back(
						static_cast<uint32_t>(pixel[0]) | static_cast<uint32_t>(pixel[1]) << 8 |
						static_cast<uint32_t>(pixel[2]) << 16 | static_cast<uint32_t>(pixel[3]) << 24
					);
				}
			}
			return signature;
		};

		// Zero is inheritance, so the renderer default's last threshold selects the narrow LOD 3 page.
		fixture.Render.SetMeshLodDefaults({1.0f, 2.0f, 3.0f}, true);
		const size_t inherited = redPixels(render());

		// A complete item override selects its LOD 2 page despite the inherited ladder.
		instance.LodMinimumDistances[0] = 1.0f;
		instance.LodMinimumDistances[1] = 2.0f;
		instance.LodMinimumDistances[2] = 5.0f;
		const size_t override = redPixels(render());
		CHECK(override > inherited);

		// An unordered override is rejected as a whole and returns to the inherited LOD 3 page.
		instance.LodMinimumDistances[0] = 3.0f;
		instance.LodMinimumDistances[1] = 2.0f;
		instance.LodMinimumDistances[2] = 1.0f;
		const size_t invalid = redPixels(render());
		CHECK(invalid == inherited);

		// Compare automatic selection with forced pages at the same transform. This
		// reads GPU output only, so a CPU SelectedLevels diagnostic cannot satisfy it.
		instance.LodMinimumDistances[0] = 0.0f;
		instance.LodMinimumDistances[1] = 0.0f;
		instance.LodMinimumDistances[2] = 0.0f;
		fixture.Render.SetMeshLodDefaults({}, true);
		instance.Frame = core::CFrame::Angles(0.0f, 0.0f, 0.7853981633974483f);
		instance.Frame.Position = {0.0f, 0.0f, -4.0f};
		instance.HalfExtent = {3.0f, 0.2f, 0.01f};
		instance.LodTargetQuadArea = 1.0f;
		const CapturedImage rotated = render();
		instance.LodTargetQuadArea = 0.000001f;
		const CapturedImage forcedDetailed = render();
		instance.LodTargetQuadArea = 1.0f;
		instance.LodMinimumDistances[0] = 1.0f;
		instance.LodMinimumDistances[1] = 2.0f;
		instance.LodMinimumDistances[2] = 3.0f;
		const CapturedImage forcedNarrow = render();
		const size_t rotatedPixels = redPixels(rotated);
		INFO(
			"inherited LOD 3 pixels: " << inherited << ", override LOD 2 pixels: " << override
									   << ", rotated LOD 0 pixels: " << rotatedPixels
		);
		CHECK(pixelSignature(rotated) == pixelSignature(forcedDetailed));
		CHECK(pixelSignature(rotated) != pixelSignature(forcedNarrow));
	}

	// Each scene starts from the renderer's own distance defaults.
	fixture.Render.SetMeshLodDefaults({-1.0f, -1.0f, -1.0f}, true);

	// The final billboard level faces the camera with upright texture coordinates.
	{
		const core::Name mesh("lod.billboard.edge");
		const core::Name texture("lod.billboard.texture");
		REQUIRE(fixture.Render.AddMesh(mesh, Quad()));
		assets::TextureData orientation;
		orientation.Width = orientation.Height = 16;
		orientation.Pixels.resize(16 * 16 * 4);
		for (uint32_t y = 0; y < orientation.Height; ++y) {
			for (uint32_t x = 0; x < orientation.Width; ++x) {
				const bool top = y < orientation.Height / 2;
				const bool left = x < orientation.Width / 2;
				const std::array<std::byte, 4> colour =
					top && left ? std::array{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}}
					: top		? std::array{std::byte{0}, std::byte{255}, std::byte{0}, std::byte{255}}
					: left		? std::array{std::byte{0}, std::byte{0}, std::byte{255}, std::byte{255}}
								: std::array{std::byte{255}, std::byte{255}, std::byte{0}, std::byte{255}};
				const size_t offset = (y * orientation.Width + x) * 4;
				std::copy(
					colour.begin(), colour.end(), orientation.Pixels.begin() + static_cast<ptrdiff_t>(offset)
				);
			}
		}
		REQUIRE(fixture.Render.AddTexture(texture, orientation));

		scene::DrawInstance instance;
		instance.Source = 1;
		instance.Frame = core::CFrame::Angles(1.5707963267948966f, 0.0f, 0.0f);
		instance.Frame.Position = {0.0f, 0.0f, -4.0f};
		instance.HalfExtent = {1.0f, 1.0f, 0.1f};
		instance.Mesh = mesh;
		instance.LodStrategyMode = scene::LodStrategy::Authored;
		instance.LodLevels = 2;
		instance.LodBillboard = texture;
		instance.LodTargetQuadArea = 1'000'000.0f;

		render::SceneTarget target{65, 65};
		render::View view;
		view.World = 945;
		view.WorldName = core::Name("lod.billboard.world");
		view.Pipeline = core::Name("lod.gpu");
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.5707963267948966f;
		view.Camera.NearPlane = 0.25f;
		view.Camera.FarPlane = 32.0f;
		view.Instances = std::span(&instance, 1);
		render::OverlayImage overlay;
		fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		const CapturedImage image = CaptureResource(
			fixture.Render,
			core::Name("albedo"),
			view.Slot,
			target.Width,
			target.Height,
			ImageFormat::Rgba8Unorm
		);
		const auto colourPixels = [&](bool top, bool red) {
			size_t count = 0;
			for (uint32_t y = 0; y < image.Height; ++y) {
				if ((y < image.Height / 2) != top) continue;
				for (uint32_t x = 0; x < image.Width / 2; ++x) {
					const size_t offset = y * image.RowStrideBytes + x * 4;
					const auto *pixel = reinterpret_cast<const uint8_t *>(image.Bytes.data() + offset);
					count += red ? pixel[0] > 200 && pixel[1] < 30 && pixel[2] < 30
								 : pixel[2] > 200 && pixel[0] < 30 && pixel[1] < 30;
				}
			}
			return count;
		};
		const size_t topRed = colourPixels(true, true);
		const size_t bottomBlue = colourPixels(false, false);
		INFO("top red pixels: " << topRed << ", bottom blue pixels: " << bottomBlue);
		CHECK(topRed > 20);
		CHECK(bottomBlue > 20);
	}
}

// Distance levels hide pieces of a mesh the picture has no place for. Neither what bones
// move into it nor what only throws its shade there is among them.
TEST_CASE(
	"a mesh with levels shows raised limbs and shades from outside the picture", "[render][gpu][lod][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	KeepAlbedo(fixture.Render);
	render::SceneTarget target{64, 64};
	render::View view;
	view.World = 947;
	view.WorldName = core::Name("lod.outside.world");
	view.Pipeline = core::Name("lod.gpu");
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = 0.25f;
	view.Camera.FarPlane = 64.0f;
	view.OverrideLighting = true;
	view.Lighting.Ambient = view.Lighting.OutdoorAmbient = {.05f, .05f, .05f};
	view.Lighting.Direct = {.8f, .8f, .8f};
	view.Lighting.Direction = core::Vector3{0.0f, -1.0f, -1.5f}.Unit();
	render::OverlayImage overlay;
	const auto draw = [&](std::span<const scene::DrawInstance> rows) {
		view.Instances = rows;
		view.Damage = {.Scene = true, .Objects = true, .Environment = true};
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	};

	{
		// At rest the sheet lies past the left edge, and its right side is pulled into view.
		const std::array names{core::Name("lod.arm.near"), core::Name("lod.arm.far")};
		assets::MeshData arm = Quad();
		arm.JointCount = 2;
		for (assets::MeshVertex &vertex : arm.Vertices) {
			vertex.Joints[0] = vertex.Position[0] > 0.0f ? 1 : 0;
			vertex.Weights[0] = 65535;
		}
		for (const core::Name name : names)
			REQUIRE(fixture.Render.AddMesh(name, arm));
		const std::array pose{core::CFrame{}, core::CFrame(core::Vector3{2, 0, 0})};
		view.JointFrames = pose;
		scene::DrawInstance row;
		row.Source = 1;
		row.Frame.Position = {-5.2f, 0.0f, -4.0f};
		row.HalfExtent = {1.0f, 1.0f, 0.01f};
		row.Tint = {1.0f, 0.0f, 0.0f};
		row.Mesh = names[0];
		row.LodMeshes[0] = names[1];
		row.LodLevels = 2;
		row.SkinCount = 2;
		const auto shown = [&](scene::LodStrategy strategy) {
			row.LodStrategyMode = strategy;
			draw(std::span(&row, 1));
			const CapturedImage image = CaptureResource(
				fixture.Render, core::Name("albedo"), view.Slot, 64, 64, ImageFormat::Rgba8Unorm
			);
			size_t count = 0;
			for (size_t pixel = 0; pixel < 64 * 64; ++pixel) {
				const std::byte *const at =
					image.Bytes.data() + pixel / 64 * image.RowStrideBytes + pixel % 64 * 4;
				count += std::to_integer<int>(at[0]) > 200 && std::to_integer<int>(at[1]) < 30;
			}
			return count;
		};
		const size_t plain = shown(scene::LodStrategy::None);
		const size_t levels = shown(scene::LodStrategy::Authored);
		INFO("the arm covers " << plain << " pixels, and " << levels << " with levels");
		CHECK(plain > 100);
		CHECK(levels == plain);
		view.JointFrames = {};
	}

	{
		// A ball past the right edge, whose shade from a lamp falls in the middle of the picture.
		// It is in front of the eye, as a mesh the eye's plane cuts through counts as seen. The
		// sun would show nothing: its map is drawn before the levels are chosen.
		const std::array names{core::Name("lod.ball.near"), core::Name("lod.ball.far")};
		for (const core::Name name : names)
			REQUIRE(fixture.Render.AddMesh(name, assets::MakeBuiltin(assets::BuiltinMesh::Sphere)));
		std::array<scene::DrawInstance, 2> rows;
		rows[0].Source = 1;
		rows[0].Frame.Position = {0.0f, -1.5f, -4.0f};
		rows[0].HalfExtent = {30.0f, 0.5f, 30.0f};
		rows[0].Tint = {.8f, .8f, .8f};
		rows[1].Source = 2;
		rows[1].Frame.Position = {8.0f, 7.0f, -7.0f};
		rows[1].HalfExtent = {1.2f, 1.2f, 1.2f};
		rows[1].Mesh = names[0];
		rows[1].LodMeshes[0] = names[1];
		rows[1].LodLevels = 2;
		view.CameraFrame = core::CFrame::LookAt({0, 0, 0}, {0, -1, -3});
		view.Lighting.Direct = {};
		render::SceneLight lamp;
		lamp.Position = {11.0f, 10.0f, -8.5f};
		lamp.Range = 40.0f;
		lamp.Colour = {60.0f, 60.0f, 60.0f};
		lamp.Shadows = true;
		view.Lights = std::span(&lamp, 1);
		const auto ground = [&](scene::LodStrategy strategy, bool shade) {
			rows[1].LodStrategyMode = strategy;
			rows[1].CastShadow = shade;
			draw(rows);
			// The slot's image is published once its frame is finished.
			REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)));
			fixture.Render.PumpCompute();
			const CapturedImage image = CaptureSlot(fixture.Render, view.Slot, 64, 64);
			double light = 0.0;
			for (size_t y = 30; y < 34; ++y)
				for (size_t x = 30; x < 34; ++x)
					light += std::to_integer<int>(image.Bytes[y * image.RowStrideBytes + x * 4]) / 16.0;
			return light;
		};
		const double open = ground(scene::LodStrategy::None, false);
		const double plain = ground(scene::LodStrategy::None, true);
		const double levels = ground(scene::LodStrategy::Authored, true);
		INFO("ground " << open << " lit, " << plain << " in the shade, " << levels << " with levels");
		CHECK(plain < open * 0.7);
		CHECK(levels < open * 0.7);
	}
}

// Equal parts that chose the same level are one draw, which shows each as if it drew alone.
TEST_CASE("parts that chose the same level share a draw", "[render][gpu][lod][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	KeepAlbedo(fixture.Render);
	const std::array names{core::Name("lod.share.near"), core::Name("lod.share.far")};
	REQUIRE(fixture.Render.AddMesh(names[0], Quad()));
	REQUIRE(fixture.Render.AddMesh(names[1], Triangle()));

	constexpr int WIDTH = 256, SIDE = 16;
	render::SceneTarget target{WIDTH, WIDTH};
	render::View view;
	view.World = 948;
	view.WorldName = core::Name("lod.share.world");
	view.Pipeline = core::Name("lod.gpu");
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = 0.25f;
	view.Camera.FarPlane = 64.0f;
	render::OverlayImage overlay;

	// By turns small ones that take the far mesh and large ones that take the near one, in three
	// colours, some of them turned. None touches another, as the order would show there.
	std::vector<scene::DrawInstance> rows;
	for (int index = 0; index < SIDE * SIDE; ++index) {
		const bool small = index % 2 != 0;
		scene::DrawInstance &row = rows.emplace_back();
		row.Source = static_cast<uint64_t>(index) + 1;
		const auto place = [](int at) { return (static_cast<float>(at) - 7.5f) * 0.6f; };
		const core::Vector3 centre{place(index % SIDE), place(index / SIDE), -5.0f};
		if (index % 5 == 0) row.Frame = core::CFrame::Angles(0.0f, 0.0f, 0.18f);
		row.Frame.Position = centre;
		row.HalfExtent = small ? core::Vector3{0.12f, 0.12f, 0.01f} : core::Vector3{0.25f, 0.25f, 0.01f};
		row.Tint = {index % 3 == 0 ? 1.0f : 0.1f, index % 3 == 1 ? 1.0f : 0.1f, index % 3 == 2 ? 1.0f : 0.1f};
		row.LodTargetQuadArea = 40.0f;
	}
	uint32_t draws = 0;
	const auto shown = [&] {
		view.Instances = rows;
		view.Damage = {.Scene = true, .Objects = true, .Environment = true};
		const auto result = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(result.Submitted);
		draws = static_cast<uint32_t>(result.DrawCalls);
		return CaptureResource(
			fixture.Render, core::Name("albedo"), view.Slot, WIDTH, WIDTH, ImageFormat::Rgba8Unorm
		);
	};

	const auto withLevels = [&](bool levelled) {
		for (int index = 0; index < SIDE * SIDE; ++index) {
			rows[index].Mesh = names[levelled ? 0 : index % 2];
			rows[index].LodMeshes[0] = levelled ? names[1] : core::Name{};
			rows[index].LodLevels = levelled ? 2 : 1;
			rows[index].LodStrategyMode = levelled ? scene::LodStrategy::Authored : scene::LodStrategy::None;
		}
	};
	const auto unlike = [&](const CapturedImage &one, const CapturedImage &other, size_t &lit) {
		size_t wrong = 0;
		lit = 0;
		for (int y = 0; y < WIDTH; ++y)
			for (int x = 0; x < WIDTH; ++x)
				for (int channel = 0; channel < 3; ++channel) {
					const auto of = [&](const CapturedImage &image) {
						return std::to_integer<int>(image.Bytes[y * image.RowStrideBytes + x * 4 + channel]);
					};
					lit += of(one) > 200;
					wrong += of(one) != of(other);
				}
		return wrong;
	};

	withLevels(false);
	const CapturedImage alone = shown();
	const uint32_t plain = draws;
	withLevels(true);
	const CapturedImage levels = shown();
	size_t lit = 0;
	size_t wrong = unlike(alone, levels, lit);
	INFO(plain << " draws without levels and " << draws << " with, " << lit << " lit, " << wrong << " wrong");
	CHECK(lit > 1000);
	CHECK(wrong == 0);
	CHECK(draws < plain + 16);

	// Kept while all stands still, and made anew when one part or what one mesh holds is another.
	CHECK(unlike(levels, shown(), lit) == 0);
	rows[37].Frame.Position.X += 0.1f;
	const CapturedImage moved = shown();
	CHECK(unlike(levels, moved, lit) > 0);
	withLevels(false);
	CHECK(unlike(shown(), moved, lit) == 0);
	withLevels(true);
	(void)shown();
	REQUIRE(fixture.Render.AddMesh(names[1], Quad()));
	const CapturedImage other = shown();
	CHECK(unlike(moved, other, lit) > 0);
	withLevels(false);
	CHECK(unlike(shown(), other, lit) == 0);
}

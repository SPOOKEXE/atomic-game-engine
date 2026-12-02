#include "portal/PortalCaptureTreeImport.hpp"

#include "../RenderFixture.hpp"
#include "PortalRendererTerminalTrace.hpp"

#include <engine/render/portal/PortalCaptureTreeComposition.hpp>
#include <engine/render/portal/PortalCaptureTreeQueue.hpp>
#include <engine/render/portal/PortalGeometry.hpp>
#include <engine/render/portal/PortalImageQueue.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/generators/catch_generators.hpp>

TEST_SUITE_ID("engine.render.portalcapturetreeimport")
TEST_DEPENDS("engine.render.portalcapturetree")

namespace {
	using namespace engine;
	using namespace engine::render;

	PortalCaptureTree
	ImportTree(const PortalCaptureLensProgram &program, size_t nodes = 2, bool wide = false) {
		PortalCaptureTree tree;
		for (size_t index = 0; index < nodes; ++index) {
			PortalCaptureTreeNode node;
			node.Producer = {"producer" + std::to_string(index), "capture", 7, index + 1};
			node.Camera.Position[0] = static_cast<float>(index);
			auto &opaque = node.Layers.Opaque;
			opaque.Key = {index + 1, "door", 2, 3};
			opaque.Status = PortalImageStatus::Ok;
			opaque.Scope = PortalImageScope::OpaqueLighting;
			opaque.CaptureLighting.emplace();
			opaque.Width = opaque.Height = 1;
			opaque.RowStride = 8;
			opaque.Pixels.resize(8);
			opaque.Depth.resize(4);
			core::ByteWriter response;
			opaque.Normal.assign(4, std::byte{255});
			response.WriteFloat(.25f);
			response.WriteFloat(1);
			response.WriteFloat(2);
			response.WriteFloat(.5f);
			opaque.AmbientResponse.assign(response.Bytes().begin(), response.Bytes().end());
			opaque.LightingBaseline = opaque.AmbientResponse;
			opaque.DirectionalResponse = opaque.AmbientResponse;
			opaque.PixelHash = assets::Hasher::Of(opaque.Pixels);
			opaque.DepthHash = assets::Hasher::Of(opaque.Depth);
			opaque.NormalHash = assets::Hasher::Of(opaque.Normal);
			opaque.AmbientResponseHash = assets::Hasher::Of(opaque.AmbientResponse);
			opaque.LightingBaselineHash = assets::Hasher::Of(opaque.LightingBaseline);
			opaque.DirectionalResponseHash = assets::Hasher::Of(opaque.DirectionalResponse);
			node.Layers.Transparent.assign(2, opaque);
			for (auto &transparent : node.Layers.Transparent) {
				transparent.Normal.clear();
				transparent.AmbientResponse.clear();
				transparent.LightingBaseline.clear();
				transparent.DirectionalResponse.clear();
				transparent.NormalHash = {};
				transparent.AmbientResponseHash = {};
				transparent.LightingBaselineHash = {};
				transparent.DirectionalResponseHash = {};
			}
			if (index != 0) {
				node.Layers.SpatialOverlay = opaque;
				node.Layers.SpatialOverlay->Depth.clear();
				node.Layers.SpatialOverlay->Normal.clear();
				node.Layers.SpatialOverlay->AmbientResponse.clear();
				node.Layers.SpatialOverlay->LightingBaseline.clear();
				node.Layers.SpatialOverlay->DirectionalResponse.clear();
				node.Layers.SpatialOverlay->DepthHash = {};
				node.Layers.SpatialOverlay->NormalHash = {};
				node.Layers.SpatialOverlay->AmbientResponseHash = {};
				node.Layers.SpatialOverlay->LightingBaselineHash = {};
				node.Layers.SpatialOverlay->DirectionalResponseHash = {};
			}
			node.Layers.Lenses.Programs.push_back(program);
			PortalCaptureLens lens;
			lens.Shader = "tree-lens";
			lens.ProgramHash = program.Hash;
			node.Layers.Lenses.Entries.push_back(lens);
			tree.Nodes.push_back(std::move(node));
			if (index == 0) continue;
			PortalCaptureTreeEdge edge;
			edge.Parent = wide ? 0 : index - 1;
			edge.Child = index;
			edge.PortalKey = wide ? "door-" + std::to_string(index) : "door";
			edge.Scale = .25f;
			PortalGeometry geometry;
			geometry.Rows.emplace_back();
			std::string error;
			REQUIRE(EncodePortalGeometry(geometry, edge.Geometry, error));
			tree.Edges.push_back(std::move(edge));
		}
		REQUIRE(ValidPortalCaptureTree(tree));
		return tree;
	}
}

TEST_CASE(
	"capture tree imports publish and retire as one owned group", "[render][gpu][portal-tree-import][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
#if ENGINE_ASSERTS_ENABLED
	test_support::PortalRendererTerminalTrace terminals(fixture.Render);
#endif
	ShaderCompiler compiler;
	const auto compiled = compiler.Compile(
		"#version 450\nlayout(location=0) out vec4 colour; void main(){colour=vec4(1);}",
		ShaderStage::Fragment,
		"tree-lens"
	);
	INFO(compiled.Error);
	REQUIRE_FALSE(compiled.Failed);
	PortalCaptureLensProgram program{
		assets::Hasher::Of(std::as_bytes(std::span(compiled.SpirV))), compiled.SpirV
	};
	auto original = ImportTree(program);
	const auto lenses = original.Nodes.front().Layers.Lenses;
	PortalImageBinding binding;
	binding.World = 7;
	binding.WorldName = core::Name("consumer");
	binding.Portal = core::Name("door");
	binding.Expected = original.Nodes.front().Layers.Opaque.Key;
	binding.ExpectedScope = PortalImageScope::OpaqueLighting;
	binding.ExpectedProjection = PortalImageProjection::Eye;
	const auto token = render::QueuePortalCaptureTree(fixture.Render, binding, std::move(original));
	REQUIRE(token != 0);
	CHECK_FALSE(render::PortalCaptureTreeReady(fixture.Render, token));
	CHECK(render::FindPortalCaptureTree(fixture.Render, token) == nullptr);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 7);
	CHECK(render::PortalImageUsage(fixture.Render).PendingCpuBytes > 0);
	SceneTarget target{17, 17};
	View view;
	view.World = binding.World;
	view.WorldName = binding.WorldName;
	view.Target = &target;
	OverlayImage overlay;
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(render::PortalCaptureTreeReady(fixture.Render, token));
	const auto *imported = render::FindPortalCaptureTree(fixture.Render, token);
	REQUIRE(imported);
	REQUIRE(imported->Nodes.size() == 2);
	CHECK(imported->Edges.front().Scale == .25f);
	CHECK(imported->MetadataBytes <= MAX_IMPORTED_PORTAL_TREE_METADATA_BYTES);
	CHECK(imported->Nodes[0].Producer.World != imported->Nodes[1].Producer.World);
	CHECK(imported->Nodes[0].Images[0] != imported->Nodes[1].Images[0]);
	CHECK(imported->Nodes[0].Images[3] == 0);
	CHECK(imported->Nodes[1].Images[3] != 0);
	CHECK(imported->Nodes[1].Binding.WorldName == binding.WorldName);
	CHECK(imported->Nodes[1].Camera.Position[0] == 1);
	CHECK(imported->Nodes[0].Lenses.Programs.empty());
	CHECK(imported->Nodes[1].Lenses.Programs.empty());
	const auto programToken = imported->Nodes[0].LensPrograms;
	REQUIRE(programToken != 0);
	CHECK(imported->Nodes[1].LensPrograms == programToken);
	const auto usage = render::PortalImageUsage(fixture.Render);
	CHECK(usage.PendingCpuBytes == 0);
	for (size_t physical : {size_t(0), size_t(1)}) {
		CAPTURE(physical);
		auto sparse = ImportTree(program, 1);
		auto &layers = sparse.Nodes[0].Layers;
		layers.Transparent.resize(physical);
		layers.SpatialOverlay = layers.Opaque;
		layers.SpatialOverlay->Depth.clear();
		layers.SpatialOverlay->Normal.clear();
		layers.SpatialOverlay->AmbientResponse.clear();
		layers.SpatialOverlay->LightingBaseline.clear();
		layers.SpatialOverlay->DirectionalResponse.clear();
		layers.SpatialOverlay->DepthHash = {};
		layers.SpatialOverlay->NormalHash = {};
		layers.SpatialOverlay->AmbientResponseHash = {};
		layers.SpatialOverlay->LightingBaselineHash = {};
		layers.SpatialOverlay->DirectionalResponseHash = {};
		REQUIRE(ValidPortalCaptureTree(sparse));
		const auto sparseToken = render::QueuePortalCaptureTree(fixture.Render, binding, std::move(sparse));
		REQUIRE(sparseToken != 0);
		fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto *sparseImport = render::FindPortalCaptureTree(fixture.Render, sparseToken);
		REQUIRE(sparseImport);
		const auto &images = sparseImport->Nodes[0].Images;
		CHECK(images[0] != 0);
		CHECK((images[1] != 0) == (physical == 1));
		CHECK(images[2] == 0);
		CHECK(images[3] != 0);
		CHECK(render::DropPortalImage(fixture.Render, images[3]));
		CHECK_FALSE(render::PortalCaptureTreeReady(fixture.Render, sparseToken));
		CHECK(render::PortalImageUsage(fixture.Render).Images == usage.Images);
		CHECK(render::PortalCaptureTreeReady(fixture.Render, token));
	}

	// The parent group was queued before this child's malformed program is refused.
	auto malformed = ImportTree(program);
	auto &badLenses = malformed.Nodes[1].Layers.Lenses;
	REQUIRE(badLenses.Programs[0].SpirV.size() > 5);
	badLenses.Programs[0].SpirV[5] = 0;
	badLenses.Programs[0].Hash = assets::Hasher::Of(std::as_bytes(std::span(badLenses.Programs[0].SpirV)));
	badLenses.Entries[0].ProgramHash = badLenses.Programs[0].Hash;
	REQUIRE(ValidPortalCaptureTree(malformed));
#if ENGINE_ASSERTS_ENABLED
	const size_t rollbackStart = terminals.Calls.size();
#endif
	CHECK(render::QueuePortalCaptureTree(fixture.Render, binding, std::move(malformed)) == 0);
#if ENGINE_ASSERTS_ENABLED
	const auto rollbackCalls = std::span(terminals.Calls).subspan(rollbackStart);
	std::vector<uint64_t> dropped, released;
	for (const auto &call : rollbackCalls) {
		if (!call.Applied || call.Token == 0) continue;
		if (call.Kind == test_support::PortalRendererTerminalKind::DropPortalImage)
			dropped.push_back(call.Token);
		else if (call.Kind == test_support::PortalRendererTerminalKind::ReleasePortalImport)
			released.push_back(call.Token);
	}
	REQUIRE(dropped.size() == 1);
	REQUIRE(released.size() == 3);
	for (const auto handle : dropped)
		CHECK(std::count_if(rollbackCalls.begin(), rollbackCalls.end(), [&](const auto &call) {
				  return call.Kind == test_support::PortalRendererTerminalKind::DropPortalImage &&
						 call.Token == handle && call.Applied;
			  }) == 1);
	for (const auto handle : released)
		CHECK(std::count_if(rollbackCalls.begin(), rollbackCalls.end(), [&](const auto &call) {
				  return call.Kind == test_support::PortalRendererTerminalKind::ReleasePortalImport &&
						 call.Token == handle && call.Applied;
			  }) == 1);
#endif
	CHECK(render::PortalImageUsage(fixture.Render).Images == usage.Images);
	CHECK(render::PortalImageUsage(fixture.Render).TextureBytes == usage.TextureBytes);
	CHECK(render::PortalImageUsage(fixture.Render).PendingCpuBytes == usage.PendingCpuBytes);
	CHECK(render::FindPortalCaptureTree(fixture.Render, token) == imported);
	CHECK(render::RetainPortalLensPrograms(fixture.Render, lenses) == programToken);
	render::ReleasePortalLensPrograms(fixture.Render, programToken);

	std::vector<uint64_t> fillers;
	while (render::PortalImageUsage(fixture.Render).Images + usage.Images <= MAX_IMPORTED_PORTAL_IMAGES) {
		auto filler = ImportTree(program, 1).Nodes.front().Layers.Opaque;
		auto owner = binding;
		owner.Portal = core::Name("capacity-filler-" + std::to_string(fillers.size()));
		filler.Key.PortalKey = owner.Portal.Text();
		owner.Expected = filler.Key;
		const auto handle = render::QueuePortalImage(fixture.Render, owner, std::move(filler));
		REQUIRE(handle != 0);
		fillers.push_back(handle);
	}
	const auto saturated = render::PortalImageUsage(fixture.Render);
	CHECK(render::QueuePortalCaptureTree(fixture.Render, binding, ImportTree(program)) == 0);
	CHECK(render::PortalImageUsage(fixture.Render).Images == saturated.Images);
	CHECK(render::PortalCaptureTreeReady(fixture.Render, token));
	for (const auto handle : fillers)
		CHECK(render::DropPortalImage(fixture.Render, handle));
	CHECK(render::PortalImageUsage(fixture.Render).Images == usage.Images);
	auto wrongBinding = binding;
	wrongBinding.Expected.CameraRevision++;
	CHECK(render::QueuePortalCaptureTree(fixture.Render, wrongBinding, ImportTree(program)) == 0);
	CHECK(render::PortalCaptureTreeReady(fixture.Render, token));

	const auto replacement = render::QueuePortalCaptureTree(fixture.Render, binding, ImportTree(program));
	REQUIRE(replacement != 0);
	CHECK(replacement != token);
	CHECK(render::PortalCaptureTreeReady(fixture.Render, token));
	CHECK_FALSE(render::PortalCaptureTreeReady(fixture.Render, replacement));
	// Retiring any child layer invalidates its whole tree without touching a newer tree.
	CHECK(render::DropPortalImage(fixture.Render, imported->Nodes[1].Images[1]));
	CHECK_FALSE(render::PortalCaptureTreeReady(fixture.Render, token));
	CHECK(render::FindPortalCaptureTree(fixture.Render, token) == nullptr);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 7);
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(render::PortalCaptureTreeReady(fixture.Render, replacement));
	fixture.Render.ForgetWorld(binding.World, core::Name("other-consumer"));
	CHECK(render::PortalCaptureTreeReady(fixture.Render, replacement));
	fixture.Render.ForgetWorld(binding.World, binding.WorldName);
	CHECK_FALSE(render::PortalCaptureTreeReady(fixture.Render, replacement));
	CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
	CHECK(render::PortalImageUsage(fixture.Render).PendingCpuBytes == 0);
	const auto freshProgram = render::RetainPortalLensPrograms(fixture.Render, lenses);
	REQUIRE(freshProgram != 0);
	CHECK(freshProgram != programToken);
	render::ReleasePortalLensPrograms(fixture.Render, freshProgram);
	const auto pending = render::QueuePortalCaptureTree(fixture.Render, binding, ImportTree(program));
	REQUIRE(pending != 0);
	fixture.Render.Shutdown();
	CHECK_FALSE(render::PortalCaptureTreeReady(fixture.Render, pending));
	CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
}

TEST_CASE(
	"ordered capture replacement retains the complete old tree until publication",
	"[render][gpu][portal-tree-import][portal-tree-replacement-capacity][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	ShaderCompiler compiler;
	const auto compiled = compiler.Compile(
		"#version 450\nlayout(location=0) out vec4 colour; void main(){colour=vec4(1);}",
		ShaderStage::Fragment,
		"tree-replacement-lens"
	);
	INFO(compiled.Error);
	REQUIRE_FALSE(compiled.Failed);
	const PortalCaptureLensProgram program{
		assets::Hasher::Of(std::as_bytes(std::span(compiled.SpirV))), compiled.SpirV
	};
	const size_t nodes = GENERATE(size_t{3}, MAX_PORTAL_CAPTURE_TREE_NODES);
	CAPTURE(nodes);
	const bool maximum = nodes == MAX_PORTAL_CAPTURE_TREE_NODES;
	auto original = ImportTree(program, nodes, maximum);
	for (auto &node : original.Nodes) {
		if (maximum) {
			node.Layers.SpatialOverlay = node.Layers.Opaque;
			node.Layers.SpatialOverlay->Depth.clear();
			node.Layers.SpatialOverlay->Normal.clear();
			node.Layers.SpatialOverlay->AmbientResponse.clear();
			node.Layers.SpatialOverlay->LightingBaseline.clear();
			node.Layers.SpatialOverlay->DirectionalResponse.clear();
			node.Layers.SpatialOverlay->DepthHash = {};
			node.Layers.SpatialOverlay->NormalHash = {};
			node.Layers.SpatialOverlay->AmbientResponseHash = {};
			node.Layers.SpatialOverlay->LightingBaselineHash = {};
			node.Layers.SpatialOverlay->DirectionalResponseHash = {};
		} else
			node.Layers.SpatialOverlay.reset();
	}
	const size_t images = nodes * (maximum ? 4 : 3);
	const auto scratchReply = original.Nodes.front().Layers.Opaque;
	REQUIRE(ValidPortalCaptureTree(original));
	auto replacement = original;
	for (auto &node : replacement.Nodes) {
		node.Layers.Opaque.Key.CameraRevision++;
		if (node.Layers.SpatialOverlay) node.Layers.SpatialOverlay->Key.CameraRevision++;
		for (auto &layer : node.Layers.Transparent)
			layer.Key.CameraRevision++;
	}
	REQUIRE(ValidPortalCaptureTree(replacement));
	PortalImageBinding binding;
	binding.World = 17;
	binding.WorldName = core::Name("tree-replacement-consumer");
	binding.Portal = core::Name("door");
	binding.Expected = original.Nodes.front().Layers.Opaque.Key;
	binding.ExpectedScope = PortalImageScope::OpaqueLighting;
	binding.ExpectedProjection = PortalImageProjection::Eye;
	const auto oldToken = render::QueuePortalCaptureTree(fixture.Render, binding, std::move(original));
	REQUIRE(oldToken != 0);
	SceneTarget target{17, 17};
	View view;
	view.World = binding.World;
	view.WorldName = binding.WorldName;
	view.Target = &target;
	OverlayImage overlay;
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(render::PortalCaptureTreeReady(fixture.Render, oldToken));
	const auto oldUsage = render::PortalImageUsage(fixture.Render);
	REQUIRE(oldUsage.Images == images);
	REQUIRE(oldUsage.PendingCpuBytes == 0);
	REQUIRE(oldUsage.TextureBytes * 2 < MAX_IMPORTED_PORTAL_TEXTURE_BYTES);
	const auto *oldTree = render::FindPortalCaptureTree(fixture.Render, oldToken);
	REQUIRE(oldTree);
	const auto oldRoot = oldTree->Nodes.front().Images[0];
	binding.Expected = replacement.Nodes.front().Layers.Opaque.Key;
	const auto newToken = render::QueuePortalCaptureTree(fixture.Render, binding, std::move(replacement));
	REQUIRE(newToken != 0);
	CHECK(newToken != oldToken);
	CHECK(render::PortalCaptureTreeReady(fixture.Render, oldToken));
	CHECK_FALSE(render::PortalCaptureTreeReady(fixture.Render, newToken));
	CHECK(render::PortalImageUsage(fixture.Render).Images == images * 2);
	CHECK(render::PortalImageUsage(fixture.Render).TextureBytes == oldUsage.TextureBytes * 2);
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(render::PortalCaptureTreeReady(fixture.Render, newToken));
	REQUIRE(render::PortalCaptureTreeReady(fixture.Render, oldToken));
	const auto *newTree = render::FindPortalCaptureTree(fixture.Render, newToken);
	REQUIRE(newTree);
	CHECK(newTree->Nodes.front().Images[0] != oldRoot);
	CHECK(newTree->Nodes.front().Binding.Expected == binding.Expected);
	CHECK(oldTree->Nodes.front().Binding.Expected.CameraRevision + 1 == binding.Expected.CameraRevision);
	if (maximum) {
		std::vector<uint64_t> scratch;
		for (size_t index = 0; index <= nodes; ++index) {
			auto reply = scratchReply;
			auto owner = binding;
			owner.Portal = core::Name("tree-composition-scratch-" + std::to_string(index));
			reply.Key.PortalKey = owner.Portal.Text();
			owner.Expected = reply.Key;
			const auto handle = render::QueuePortalImage(fixture.Render, owner, std::move(reply));
			REQUIRE(handle != 0);
			scratch.push_back(handle);
		}
		CHECK(render::PortalImageUsage(fixture.Render).Images == MAX_IMPORTED_PORTAL_IMAGES);
		auto overflow = ImportTree(program);
		auto overflowBinding = binding;
		overflowBinding.Expected = overflow.Nodes.front().Layers.Opaque.Key;
		CHECK(render::QueuePortalCaptureTree(fixture.Render, overflowBinding, std::move(overflow)) == 0);
		CHECK(render::PortalCaptureTreeReady(fixture.Render, oldToken));
		CHECK(render::PortalCaptureTreeReady(fixture.Render, newToken));
		for (const auto handle : scratch)
			CHECK(render::DropPortalImage(fixture.Render, handle));
	}
	render::DropPortalCaptureTree(fixture.Render, oldToken);
	CHECK_FALSE(render::PortalCaptureTreeReady(fixture.Render, oldToken));
	CHECK(render::PortalCaptureTreeReady(fixture.Render, newToken));
	CHECK(render::PortalImageUsage(fixture.Render).Images == oldUsage.Images);
	CHECK(render::PortalImageUsage(fixture.Render).TextureBytes == oldUsage.TextureBytes);
	render::DropPortalCaptureTree(fixture.Render, newToken);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
	CHECK(render::PortalImageUsage(fixture.Render).TextureBytes == 0);
}

TEST_CASE(
	"capture tree leases survive owner release and obey hard retirement",
	"[render][gpu][portal-tree-import][.]"
) {
	const int retirement = GENERATE(0, 1, 2);
	test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
#if ENGINE_ASSERTS_ENABLED
	test_support::PortalRendererTerminalTrace terminals(renderer);
#endif
	ShaderCompiler compiler;
	const auto compiled = compiler.Compile(
		"#version 450\nlayout(location=0) out vec4 colour; void main(){colour=vec4(1);}",
		ShaderStage::Fragment,
		"leased-tree-lens"
	);
	REQUIRE_FALSE(compiled.Failed);
	const PortalCaptureLensProgram program{
		assets::Hasher::Of(std::as_bytes(std::span(compiled.SpirV))), compiled.SpirV
	};
	const auto queue = [&](uint64_t revision) {
		auto tree = ImportTree(program, 1);
		tree.Nodes.front().Layers.Lenses = {};
		tree.Nodes.front().Layers.Opaque.Key.CameraRevision = revision;
		for (auto &layer : tree.Nodes.front().Layers.Transparent)
			layer.Key = tree.Nodes.front().Layers.Opaque.Key;
		PortalImageBinding binding;
		binding.World = 7;
		binding.WorldName = core::Name("consumer");
		binding.Portal = core::Name("door");
		binding.Expected = tree.Nodes.front().Layers.Opaque.Key;
		binding.ExpectedScope = PortalImageScope::OpaqueLighting;
		binding.ExpectedProjection = PortalImageProjection::Eye;
		const auto token = render::QueuePortalCaptureTree(renderer, binding, std::move(tree));
		REQUIRE(token != 0);
		CHECK(render::AcquirePortalCaptureTreeLease(renderer, token) == 0);
		SceneTarget target{17, 17};
		View view;
		view.World = binding.World;
		view.WorldName = binding.WorldName;
		view.Target = &target;
		OverlayImage overlay;
		renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(render::PortalCaptureTreeReady(renderer, token));
		return token;
	};
	const auto oldTree = queue(1);
	const auto oldImage = render::FindPortalCaptureTree(renderer, oldTree)->Nodes.front().Images[0];
	const auto oldPreviewLease = render::AcquirePortalCaptureTreeLease(renderer, oldTree);
	REQUIRE(oldPreviewLease != 0);
	SceneTarget target{17, 17};
	View referenceBody;
	const auto &referenceBinding = render::FindPortalCaptureTree(renderer, oldTree)->Nodes.front().Binding;
	referenceBody.World = referenceBinding.World;
	referenceBody.WorldName = referenceBinding.WorldName;
	referenceBody.Slot = referenceBinding.ViewSlot;
	referenceBody.Target = &target;
	uint64_t oldPreparation = 0;
	REQUIRE(
		render::BeginPortalCaptureTreePreparation(renderer, oldTree, referenceBody, oldPreparation) ==
		PortalTreeCompositionStatus::Pending
	);
	REQUIRE(oldPreparation != 0);
	const auto usage = render::PortalImageUsage(renderer);
	render::ReleasePortalCaptureTree(renderer, oldTree);
	render::ReleasePortalCaptureTree(renderer, oldTree);
	REQUIRE(render::PortalCaptureTreeReady(renderer, oldTree));
	// A released preview cannot gain a new owner, but its admitted preparation remains live.
	CHECK(render::AcquirePortalCaptureTreeLease(renderer, oldTree) == 0);
	CHECK(render::PortalImageUsage(renderer).Images == usage.Images);
	CHECK(render::PortalImageUsage(renderer).TextureBytes == usage.TextureBytes);
	const auto replacement = queue(2);
	const auto replacementPreviewLease = render::AcquirePortalCaptureTreeLease(renderer, replacement);
	REQUIRE(replacementPreviewLease != 0);
	uint64_t replacementPreparation = 0;
	REQUIRE(
		render::BeginPortalCaptureTreePreparation(
			renderer, replacement, referenceBody, replacementPreparation
		) == PortalTreeCompositionStatus::Pending
	);
	REQUIRE(replacementPreparation != 0);
	// Two resident trees own a preview and preparation lease each. A fifth owner is refused.
	CHECK(render::AcquirePortalCaptureTreeLease(renderer, replacement) == 0);
	CHECK(render::AcquirePortalCaptureTreeLease(renderer, oldTree) == 0);
	CHECK(
		render::FindPortalCaptureTree(renderer, oldTree)->Nodes.front().Binding.Expected.CameraRevision == 1
	);
	CHECK(
		render::FindPortalCaptureTree(renderer, replacement)->Nodes.front().Binding.Expected.CameraRevision ==
		2
	);
	if (retirement == 0) {
		render::ReleasePortalCaptureTreeLease(renderer, oldPreviewLease);
		render::CancelPortalCaptureTreePreparation(renderer, oldPreparation);
	} else if (retirement == 1)
		render::DropPortalCaptureTree(renderer, oldTree);
	else
		CHECK(render::DropPortalImage(renderer, oldImage));
	CHECK_FALSE(render::PortalCaptureTreeReady(renderer, oldTree));
	REQUIRE(render::PortalCaptureTreeReady(renderer, replacement));
	const auto third = render::AcquirePortalCaptureTreeLease(renderer, replacement);
	REQUIRE(third != 0);
	CHECK(third != oldPreviewLease);
	render::ReleasePortalCaptureTreeLease(renderer, third);
	render::ReleasePortalCaptureTreeLease(renderer, replacementPreviewLease);
	render::CancelPortalCaptureTreePreparation(renderer, replacementPreparation);
	CHECK(render::PortalCaptureTreeReady(renderer, replacement));
	const auto worldLease = render::AcquirePortalCaptureTreeLease(renderer, replacement);
	REQUIRE(worldLease != 0);
	render::ReleasePortalCaptureTree(renderer, replacement);
	renderer.ForgetWorld(7, core::Name("consumer"));
	CHECK_FALSE(render::PortalCaptureTreeReady(renderer, replacement));
	render::ReleasePortalCaptureTreeLease(renderer, worldLease);
	CHECK(render::PortalImageUsage(renderer).Images == 0);
	CHECK(render::PortalImageUsage(renderer).PendingCpuBytes == 0);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.AppliedCount(test_support::PortalRendererTerminalKind::DropCaptureTree, oldTree) == 1);
	CHECK(
		terminals.AppliedCount(test_support::PortalRendererTerminalKind::DropCaptureTree, replacement) == 1
	);
	CHECK(
		terminals.AppliedCount(test_support::PortalRendererTerminalKind::ReleaseCaptureTreeLease, third) == 1
	);
	CHECK(
		terminals.AppliedCount(
			test_support::PortalRendererTerminalKind::ReleaseCaptureTreeLease, replacementPreviewLease
		) == 1
	);
	CHECK(
		terminals.AppliedCount(
			test_support::PortalRendererTerminalKind::ReleaseCaptureTreeLease, worldLease
		) == 1
	);
	if (retirement == 0)
		CHECK(
			terminals.AppliedCount(
				test_support::PortalRendererTerminalKind::ReleaseCaptureTreeLease, oldPreviewLease
			) == 1
		);
#endif
}

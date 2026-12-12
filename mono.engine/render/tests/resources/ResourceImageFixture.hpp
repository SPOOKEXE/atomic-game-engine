// Shared helpers for the ResourceImage test files: graph image capture
// installs, image await loops, the forced G-buffer failure guard and the body
// aperture comparison.
#pragma once

#include "../RenderFixture.hpp"
#include "../portal/PortalRendererTerminalTrace.hpp"
#include "DisplayColour.hpp"
#include "RendererTestHooks.hpp"
#include "capture/AmbientOcclusionCapture.hpp"
#include "capture/DataCaptureCompact.hpp"
#include "portal/PortalResidentImages.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/capture/DataFactoryHookBind.hpp>
#include <engine/render/capture/ScriptDataCaptureBridge.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/portal/PortalDraws.hpp>
#include <engine/render/portal/PortalImageImport.hpp>
#include <engine/render/portal/PortalImageQueue.hpp>
#include <engine/render/portal/PortalImageRuntime.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/resources/EditableMeshes.hpp>
#include <engine/render/resources/ResourceImage.hpp>
#include <engine/render/resources/ResourceImageQueue.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/DataFactory.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <glm/packing.hpp>

#include <algorithm>
#include <array>
#include <cfenv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>

namespace resource_image_test {
	using namespace engine;

	// How long a test polls for GPU work before failing. Completion is awaited,
	// never timed: the limit only bounds a capture that will never finish, and a
	// loaded machine can take many seconds to retire one.
	inline constexpr auto AWAIT_LIMIT = std::chrono::seconds(60);

	struct ForcedGBufferFailure {
		ForcedGBufferFailure() {
			render::test_support::SetForceGBufferPipelineFailure(true);
		}

		~ForcedGBufferFailure() {
			render::test_support::SetForceGBufferPipelineFailure(false);
		}
	};

	inline void InstallImageCapture(
		render::Renderer &renderer,
		std::string_view resource = "lit",
		bool depth = false,
		bool ambient = false,
		bool directional = false,
		std::string_view pipelineName = "image-export-pipeline"
	) {
		graph::PipelineDocument document, frameTail;
		if (directional)
			document.Record(
				{.Kind = graph::EditKind::AddResource,
				 .Name = core::Name("directional-response"),
				 .Resource = graph::ResourceKind::Colour,
				 .Format = graph::ResourceFormat::RGBA32F}
			);
		if (ambient)
			document.Record(
				{.Kind = graph::EditKind::AddResource,
				 .Name = core::Name("lighting-baseline"),
				 .Resource = graph::ResourceKind::Colour,
				 .Format = graph::ResourceFormat::RGBA32F}
			);
		const auto base = graph::FlatDocument(graph::DefaultPbrDocument());
		bool shared = false;
		for (const auto &edit : base.Edits()) {
			if (edit.Kind == graph::EditKind::AddNode)
				shared = ambient && edit.Scope == graph::NodeScope::Frame;
			(shared ? frameTail : document).Record(edit);
			if (directional && edit.Kind == graph::EditKind::Writes && edit.Target == core::Name("lit"))
				document.Record(
					{.Kind = graph::EditKind::Writes,
					 .Target = core::Name("directional-response"),
					 .Key = core::Name("directional-response")}
				);
			if (ambient && edit.Kind == graph::EditKind::Writes && edit.Target == core::Name("lit"))
				document.Record(
					{.Kind = graph::EditKind::Writes,
					 .Target = core::Name("lighting-baseline"),
					 .Key = core::Name("lighting-baseline")}
				);
		}
		if (ambient) {
			document.Record(
				{.Kind = graph::EditKind::AddResource,
				 .Name = core::Name("ambient-response"),
				 .Resource = graph::ResourceKind::Colour,
				 .Format = graph::ResourceFormat::RGBA32F}
			);
			document.Record(
				{.Kind = graph::EditKind::AddNode,
				 .Name = core::Name("ambient-response"),
				 .NodeKind = core::Name("ambient-response")}
			);
			for (const auto &[port, input] : std::array<std::pair<const char *, const char *>, 5>{
					 {{"albedo", "albedo"},
					  {"normal", "normal"},
					  {"material", "material"},
					  {"depth", "linear-depth"},
					  {"occlusion", "occlusion"}}
				 })
				document.Record(
					{.Kind = graph::EditKind::Reads, .Target = core::Name(input), .Key = core::Name(port)}
				);
			document.Record(
				{.Kind = graph::EditKind::Writes,
				 .Target = core::Name("ambient-response"),
				 .Key = core::Name("response")}
			);
		}
		for (const auto &edit : frameTail.Edits())
			document.Record(edit);
		document.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = core::Name("image-export"),
			 .NodeKind = core::Name("capture"),
			 .Scope = graph::NodeScope::Frame}
		);
		document.Record(
			{.Kind = graph::EditKind::Reads, .Target = core::Name(resource), .Key = core::Name("source")}
		);
		if (depth)
			document.Record(
				{.Kind = graph::EditKind::Reads,
				 .Target = core::Name("linear-depth"),
				 .Key = core::Name("depth")}
			);
		if (ambient)
			for (const char *resource : {"normal", "ambient-response", "lighting-baseline"})
				document.Record(
					{.Kind = graph::EditKind::Reads,
					 .Target = core::Name(resource),
					 .Key = core::Name(resource)}
				);
		if (directional)
			document.Record(
				{.Kind = graph::EditKind::Reads,
				 .Target = core::Name("directional-response"),
				 .Key = core::Name("directional-response")}
			);
		document.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = core::Name("image-export-object-ids"),
			 .NodeKind = core::Name("capture"),
			 .Scope = graph::NodeScope::Frame}
		);
		document.Record(
			{.Kind = graph::EditKind::Reads, .Target = core::Name("object-ids"), .Key = core::Name("source")}
		);
		for (const auto &[node, resource] : std::array<std::pair<const char *, const char *>, 2>{
				 {{"image-export-semantic-ids", "semantic-ids"}, {"image-export-part-ids", "part-ids"}}
			 }) {
			document.Record(
				{.Kind = graph::EditKind::AddNode,
				 .Name = core::Name(node),
				 .NodeKind = core::Name("capture"),
				 .Scope = graph::NodeScope::Frame}
			);
			document.Record(
				{.Kind = graph::EditKind::Reads, .Target = core::Name(resource), .Key = core::Name("source")}
			);
		}
		graph::RenderGraph pipeline;
		core::Name offender;
		REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(core::Name(pipelineName), pipeline));
	}

	inline void InstallFailedImageCapture(render::Renderer &renderer) {
		const core::Name failure("fixture-after-image-export");
		graph::NodeKindSpec spec;
		spec.Kind = failure;
		spec.Scope = graph::NodeScope::Frame;
		spec.Queue = graph::ExecutionQueue::Cpu;
		spec.Inputs.push_back({.Name = core::Name("source"), .Kind = graph::ResourceKind::Texture});
		REQUIRE(graph::RegisterNodeKind(std::move(spec)));
		REQUIRE(renderer.InstallNodeHandler(failure, [](const graph::RunContext &) { return false; }));
		graph::PipelineDocument document = graph::DefaultPbrDocument();
		for (const core::Name name : {core::Name("image-export"), failure}) {
			document.Record(
				{.Kind = graph::EditKind::AddNode,
				 .Name = name,
				 .NodeKind = name == failure ? failure : core::Name("capture"),
				 .Scope = graph::NodeScope::Frame}
			);
			document.Record(
				{.Kind = graph::EditKind::Reads, .Target = core::Name("lit"), .Key = core::Name("source")}
			);
		}
		graph::RenderGraph pipeline;
		core::Name offender;
		REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(core::Name("image-export-pipeline"), pipeline));
	}

	inline std::vector<render::ResourceImage> AwaitImages(render::Renderer &renderer, size_t wanted) {
		std::vector<render::ResourceImage> images;
		const auto deadline = std::chrono::steady_clock::now() + AWAIT_LIMIT;
		while (images.size() < wanted && std::chrono::steady_clock::now() < deadline) {
			for (auto &image : render::TakeResourceImages(renderer)) {
				images.push_back(std::move(image));
			}
			if (images.size() < wanted) {
				SDL_Delay(1);
			}
		}
		REQUIRE(images.size() == wanted);
		return images;
	}

	inline std::vector<render::ResourceImage>
	AwaitImageGroup(render::Renderer &renderer, std::span<const uint64_t> tokens) {
		const auto deadline = std::chrono::steady_clock::now() + AWAIT_LIMIT;
		while (std::chrono::steady_clock::now() < deadline) {
			if (auto images = render::TakeResourceImages(renderer, tokens)) return std::move(*images);
			SDL_Delay(1);
		}
		FAIL("resource image group did not complete");
		return {};
	}

	inline render::ResourceImage AwaitImage(render::Renderer &renderer, uint64_t token) {
		const auto deadline = std::chrono::steady_clock::now() + AWAIT_LIMIT;
		while (std::chrono::steady_clock::now() < deadline) {
			if (auto image = render::TakeResourceImage(renderer, token)) {
				return std::move(*image);
			}
			SDL_Delay(1);
		}
		FAIL("resource image fence did not complete");
		return {};
	}
}

using namespace resource_image_test;

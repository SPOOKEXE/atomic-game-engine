#pragma once

// The immutable pipeline package and diagnostics produced at admission.

#include "diagnostics/FramePlanDiagnostics.hpp"
#include "pipeline/ImageFormats.hpp"
#include "pipeline/PipelineNodeLookup.hpp"
#include "presentation/IdentityForwarding.hpp"

#include <engine/core/Name.hpp>
#include <engine/graph/ExecutionPlan.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineProfile.hpp>
#include <engine/graph/Recursion.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/RenderStage.hpp>
#include <engine/render/pipeline/Capabilities.hpp>
#include <engine/render/pipeline/PipelineAdmission.hpp>
#include <engine/render/upscale/Upscaler.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace engine::render {
	// Built-in handler families represented in the retained-node plan.
	enum RetainedNodeFamily : uint16_t {
		RetainedUpload = 1u << 0,
		RetainedShadow = 1u << 1,
		RetainedMirror = 1u << 2,
		RetainedSurface = 1u << 4,
		RetainedAuthored = 1u << 5,
		RetainedShading = 1u << 6,
		RetainedGeometry = 1u << 7,
	};

	// What admission settled about one graph resource that holds pixels.
	struct ImageUse {
		// First written by a pass that makes a finished picture. It is held in the
		// swapchain's format unless a node asks for another width.
		bool Presented = false;
		// A node asks for a precision on it. Never set on a `Presented` image that
		// asks for the width a swapchain has anyway.
		bool Asked = false;
		// Holds values a display shows as they are, in a format that could hold
		// linear light. A pass drawing into it encodes what it writes.
		bool Encoded = false;
		// A storage image that a pass also clears or draws into.
		bool Drawn = false;
	};

	// How a pipeline splits a view between the size its scene is drawn at and the
	// size it is shown at. The defaults are a pipeline with no `upscale` node.
	struct UpscalePlan {
		// The enabled `upscale` node, or invalid when there is none.
		graph::NodeId Node;
		UpscaleMethod Method = UpscaleMethod::Temporal;
		// The drawn part of each side.
		float Scale = 1.0f;
		// Whether the camera is jittered and the picture is built over many frames.
		bool Temporal = false;
		// Whether anything reads the motion a `velocity` node finds. The node does
		// nothing otherwise.
		bool Velocity = false;
		// Frames drawn after the last change, for nodes whose picture gets better
		// while nothing happens.
		uint32_t Settle = 1;
		// Every pass that lights the picture can take the sun's shadow from rays.
		bool SunTraced = true;
		// Whether a node needs to know where things were last frame, which makes
		// every view of the pipeline keep a `TemporalView`.
		bool History = false;
	};

	// One complete renderer execution package. Compile before replacing a registry entry.
	struct InstalledPipeline {
		core::Name Name;
		graph::RenderGraph Graph;
		graph::CompiledGraph Compiled;
		graph::RenderStageProjection Projection;
		std::vector<graph::NodeId> EntityNodes;
		// Whether a camera with parallel rays is moved onto whole pixels.
		bool SnapsToPixels = false;
		// Nodes that must still execute while scene inputs are retained. This
		// includes output/custom nodes and the forward closure from history.
		std::vector<uint8_t> RetainedNodes;
		uint16_t RetainedFamilies = 0;
		graph::ExecutionSchedule Schedule;
		graph::ResourceAliasPlan Aliases;
		std::vector<detail::IdentityContract> Identities;
		std::vector<graph::ResourceId> IdentitySources;
		// SDL currently submits these buffers in order on one unified queue.
		std::vector<graph::PlannedCommandBuffer> Buffers;
		uint64_t Revision = 0;
		// Resource name id to the renderer's fixed role for it, filled when the
		// pipeline is installed. A resource with no fixed role has no entry.
		std::vector<std::pair<uint32_t, uint8_t>> Roles;
		// One entry per resource of `Graph`, by its index.
		std::vector<ImageUse> Images;
		// What the images the renderer makes for each view are stored as.
		ViewImageFormats Formats;
		UpscalePlan Upscale;
		// Whether a node reads the picture of the frame before, which every view then keeps.
		bool ReadsLastFrame = false;
		detail::EnabledNodeIndex NodeLookup;
		mutable FramePlanDiagnosticCache PlanDiagnostics;
		// What every texture a node resolves asks each frame, worked out once by
		// `IndexResources`: each answer was a walk over every node or every
		// resource. By resource index, the scope of the nodes that write it.
		std::vector<graph::NodeScope> ResourceScopes;
		// By resource name id, ascending: the name its allocation is kept under.
		std::vector<std::pair<uint32_t, core::Name>> TargetNamesByName;
		// What the frame allows each source of inner views.
		graph::FrameRecursion Recursion;
	};

	// Whether an enabled node reads what a `last-frame` node gives.
	bool ReadsLastFrame(const graph::RenderGraph &pipeline);

	// The widest scope of any node that writes `resource`: `View` over `World`
	// over `Frame`.
	graph::NodeScope WriterScope(const graph::RenderGraph &graph, graph::ResourceId resource);

	// The name the allocation of the first resource called `resource` is kept
	// under, or `resource` itself when no resource has that name.
	core::Name AllocationName(
		const graph::RenderGraph &graph, const graph::ResourceAliasPlan &aliases, core::Name resource
	);

	// Fills the per-resource tables of `pipeline` from its graph and aliases.
	void IndexResources(InstalledPipeline &pipeline);

	// The output port a node's write goes to, by the name it states or else by
	// position. Null when the kind declares none there.
	const graph::PortSpec *
	WrittenPort(const graph::Node &node, const graph::NodeKindSpec &spec, size_t output);

	struct PipelineCompilation {
		std::optional<InstalledPipeline> Package;
		PipelineFailure Failure;

		explicit operator bool() const {
			return Package.has_value();
		}
	};

	PipelineCompilation CompilePipeline(
		core::Name name,
		const graph::RenderGraph &pipeline,
		const DeviceCaps *caps,
		std::span<const core::Name> customKinds
	);

}

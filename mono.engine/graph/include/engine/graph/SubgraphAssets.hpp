#pragma once

// A subgraph as an asset: which revision it is, what a composite may set on it,
// who uses it, and whether a set may be replaced by an edited one.
//
// The document text is the asset. A **version** is a number its author states and
// raises when a port or parameter changes. A **revision** is a hash of the content,
// so two hosts that hold the same text name the same revision. A **published**
// subgraph is a copy that never changes, held in the same set under `name@version`.
//
// Nothing here knows a device. Whether a frame can run comes in as a function, which
// lets a test, Studio and a headless host use one rule for one replacement.
//
// @tier L9 · shared

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace engine::graph {

	// One thing a composite of a subgraph may set.
	//
	// @since v0.28
	struct SubgraphParameter {
		// The parameter's name and control. `Default` is what the subgraph itself
		// sets, else what the node kind declares.
		ParameterSpec Spec;

		// A node of the subgraph and the setting of it that this drives.
		struct Target {
			core::Name Node{};
			core::Name Setting{};
		};
		std::vector<Target> Targets;
	};

	// The parameters of a subgraph in line order.
	//
	// @param library Where its composites look first. May be null.
	// @return Empty for a document that has none or does not expand.
	std::vector<SubgraphParameter>
	ParametersOf(const PipelineDocument &document, const PipelineSet *library = nullptr);

	// The version a subgraph states. 1 when it states none.
	uint32_t VersionOf(const PipelineDocument &document);

	// What a document computes, as one number: its lines and the revisions of the
	// subgraphs it uses. Where a node sits on a canvas, groups, comments and previews
	// do not count. The same on every machine.
	uint64_t RevisionOf(const PipelineDocument &document, const PipelineSet *library = nullptr);

	// A revision as sixteen hex digits, which is how a panel and a message show it.
	std::string RevisionText(uint64_t revision);

	// Whether a name is one `PublishSubgraph` gives, and so one nothing may change.
	bool IsPublishedName(core::Name name);

	// Adds an immutable copy of a subgraph to the set as `name@version`.
	//
	// The copy holds the nodes of every subgraph it used, so a later change to one of
	// those does not reach it. A composite uses it by naming it.
	//
	// @param error Why not: an unknown name, a whole frame, one that does not expand,
	//              or a version that was published with other content.
	// @return The copy's name, or an invalid one. Publishing the same content twice
	//         gives the name again.
	core::Name PublishSubgraph(PipelineSet &set, core::Name name, std::string &error);

	// One composite somewhere in a set.
	//
	// @since v0.28
	struct SubgraphInstance {
		// The document of the set it is reached from.
		core::Name Document{};
		// Its path in that document: `glow`, or `outer/inner` when they nest.
		core::Name Path{};
		// The subgraph it names.
		core::Name Graph{};
		// The version it states, or 0.
		uint32_t WiredFor = 0;
	};

	// The composites a document places itself, in order.
	std::vector<SubgraphInstance> CompositesOf(const PipelineDocument &document);

	// Every composite of a document, those inside its subgraphs included, in the order
	// they run. At most `RenderGraph::MAXIMUM_NODES`, which is what a frame may hold.
	std::vector<SubgraphInstance>
	InstancesIn(const PipelineSet &set, core::Name document, const PipelineDocument &source);

	// What replacing one pipeline set with another does, worked out before anything is
	// replaced.
	//
	// @since v0.28
	struct ReplacementPlan {
		// The documents that were added, removed or edited.
		std::vector<core::Name> Changed;
		// The composites whose nodes come out different, by frame. An instance under a
		// changed one is listed as well.
		std::vector<SubgraphInstance> Touched;
		// The frames that draw something else.
		std::vector<core::Name> Frames;

		// The document that stops the replacement, and why. Invalid when nothing does.
		core::Name Refused{};
		std::string Reason;

		explicit operator bool() const {
			return !Refused.IsValid();
		}

		// `3 instances in 2 frames`, for a status line.
		std::string Summary() const;
	};

	// Whether a document can run as part of a set, and why not. A host asks its device.
	using PipelineAdmission =
		std::function<bool(const PipelineDocument &document, const PipelineSet &set, std::string &reason)>;

	// Works out what `after` changes and whether it may take `before`'s place.
	//
	// - An edited frame has to run. A frame that only uses what was edited has to run
	//   as well, unless it did not run before either.
	// - A frame an edited one names for its inner views has to be a frame of the set,
	//   and one that is named may not go away.
	// - An edited subgraph has to expand, and its lines have to be sound.
	// - A published subgraph may be added and never changed or removed.
	//
	// Nothing is modified. A caller keeps `before` when the plan is refused, so the
	// last working frame stays.
	//
	// @param admit What the host says about one document.
	ReplacementPlan
	PlanReplacement(const PipelineSet &before, const PipelineSet &after, const PipelineAdmission &admit);

	// Writes a composite's bindings and settings as its subgraph spells them now, and
	// states that version. What expansion does in passing, made permanent.
	//
	// @param composite The composite's node name in `document`.
	// @param onto      Another revision of the same subgraph to use from now on, such
	//                  as a published one. Invalid keeps the one it names.
	// @return False with `error` when there is no such composite or it cannot be bound.
	bool MigrateComposite(
		PipelineDocument &document,
		const PipelineSet *library,
		core::Name composite,
		std::string &error,
		core::Name onto = {}
	);

	// A port or parameter that changed its name.
	struct Renamed {
		core::Name Was{};
		// Invalid when it was removed.
		core::Name Now{};
	};

	// Notes in a subgraph that names on one side of its boundary changed, all at once,
	// so composites wired for the version before still bind. One line covers a name
	// that changes more than once. Nothing is noted for a subgraph at version 1, which
	// has no version before it.
	//
	// @param side `input`, `output` or `parameter`.
	void RecordRenames(PipelineDocument &document, std::string_view side, std::span<const Renamed> renames);

	// The resources that hold the same thing in both frames, so what a renderer has in
	// them stays good across a replacement.
	//
	// A resource counts when its descriptor is the same and every enabled node that
	// feeds it, however far up, has the same kind, settings and wiring. History that
	// does not count starts again from nothing, as after a cut, so a new effect never
	// blends with what the old one left behind.
	//
	// @return Names of `after`'s resources, in declaration order.
	std::vector<core::Name> UnchangedResources(const RenderGraph &before, const RenderGraph &after);
}

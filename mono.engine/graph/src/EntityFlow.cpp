#include "StableFilter.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/EntityFlow.hpp>
#include <engine/graph/RowBounds.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/scene/RowFacts.hpp>
#include <engine/scene/RowRanks.hpp>
#include <engine/scene/Tagging.hpp>

#include <algorithm>

namespace engine::graph {

	void EntityFlow::Clear() {
		// **The storage is kept and the lists are emptied**, because this runs
		// once per view per frame and the vectors are the only allocation in the
		// whole of this file. A steady scene settles to zero.
		for (EntityList &list : Lists) {
			list.Indices.clear();
			list.WholeDrawList = false;
			list.WholeCount = 0;
		}
		Live = 0;
	}

	void EntityFlow::Set(core::Name name, std::span<const uint32_t> indices) {
		std::vector<uint32_t> &into = Open(name);
		into.assign(indices.begin(), indices.end());
	}

	std::vector<uint32_t> &EntityFlow::Open(core::Name name, bool wholeDrawList) {
		for (size_t index = 0; index < Live; index++) {
			if (Lists[index].Name == name) {
				Lists[index].Indices.clear();
				Lists[index].WholeDrawList = wholeDrawList;
				Lists[index].WholeCount = 0;
				return Lists[index].Indices;
			}
		}

		// Reuse a slot a previous view left behind before growing.
		if (Live < Lists.size()) {
			EntityList &list = Lists[Live++];
			list.Name = name;
			list.Indices.clear();
			list.WholeDrawList = wholeDrawList;
			list.WholeCount = 0;
			return list.Indices;
		}

		Lists.push_back(EntityList{name, {}, wholeDrawList});
		Live = Lists.size();
		return Lists.back().Indices;
	}

	void EntityFlow::OpenWhole(core::Name name, size_t count) {
		(void)Open(name, true);
		for (size_t index = 0; index < Live; index++)
			if (Lists[index].Name == name) Lists[index].WholeCount = count;
		if (Rows.size() < count) AllEntities(count, Rows);
	}

	std::span<const uint32_t> EntityFlow::Get(core::Name name) const {
		for (size_t index = 0; index < Live; index++) {
			if (Lists[index].Name == name) {
				if (Lists[index].WholeCount > 0)
					return std::span<const uint32_t>(Rows).first(Lists[index].WholeCount);
				return Lists[index].Indices;
			}
		}
		return {};
	}

	bool EntityFlow::Has(core::Name name) const {
		for (size_t index = 0; index < Live; index++) {
			if (Lists[index].Name == name) {
				return true;
			}
		}
		return false;
	}

	bool EntityFlow::IsWholeDrawList(core::Name name) const {
		for (size_t index = 0; index < Live; index++) {
			if (Lists[index].Name == name) {
				return Lists[index].WholeDrawList;
			}
		}
		return false;
	}

	void EntityFlow::MarkWholeDrawList(core::Name name, bool wholeDrawList) {
		for (size_t index = 0; index < Live; index++) {
			if (Lists[index].Name == name) {
				Lists[index].WholeDrawList = wholeDrawList;
				return;
			}
		}
	}

	void Viewpoints::Clear() {
		Live = 0;
	}

	void Viewpoints::Set(core::Name name, const Viewpoint &viewpoint) {
		for (size_t index = 0; index < Live; index++) {
			if (Entries[index].Name == name) {
				Entries[index].Value = viewpoint;
				return;
			}
		}

		if (Live < Entries.size()) {
			Entries[Live].Name = name;
			Entries[Live].Value = viewpoint;
			Live++;
			return;
		}

		Entries.push_back(Entry{name, viewpoint});
		Live = Entries.size();
	}

	bool Viewpoints::Get(core::Name name, Viewpoint &out) const {
		for (size_t index = 0; index < Live; index++) {
			if (Entries[index].Name == name) {
				out = Entries[index].Value;
				return true;
			}
		}
		return false;
	}

	glm::mat4 ViewProjectionOf(const Viewpoint &viewpoint, float aspect) {
		// **A fitted projection wins, and it has to.** A light's box comes from
		// the scene bound rather than from a field of view, so resolving it
		// through a lens would replace the thing that makes shadows cover the
		// scene with a guess about how wide the light is.
		if (viewpoint.Fitted) {
			return viewpoint.Projection;
		}
		return scene::ResolveCamera(viewpoint.Frame, viewpoint.Lens, aspect).ViewProjection;
	}

	namespace {
		// Where a viewpoint's distances are measured from.
		scene::Viewer ViewerAt(const Viewpoint &viewpoint) {
			return viewpoint.Fitted
					   ? scene::ViewerOf(viewpoint.Frame, viewpoint.Projection * viewpoint.Frame.ToMatrix())
					   : scene::ViewerOf(viewpoint.Frame, viewpoint.Lens);
		}
	}

	void AllEntities(size_t count, std::vector<uint32_t> &into) {
		into.resize(count);
		for (size_t index = 0; index < count; index++) {
			into[index] = static_cast<uint32_t>(index);
		}
	}

	size_t FilterByFrustum(
		std::span<const scene::DrawInstance> instances,
		std::span<const uint32_t> from,
		const Frustum &frustum,
		std::vector<uint32_t> &into
	) {
		return detail::StableFilter(
			from.size(),
			[&](size_t at) { return from[at]; },
			[&](uint32_t index) {
				return index < instances.size() &&
					   MaySee(frustum, instances[index], BoundsOf(instances[index]));
			},
			into
		);
	}

	size_t FilterByTag(
		std::span<const scene::DrawInstance> instances,
		std::span<const uint32_t> from,
		uint32_t mask,
		std::vector<uint32_t> &into
	) {
		into.clear();

		// **Zero keeps everything.** An unset filter is the common case - a node
		// somebody dropped in and has not configured - and the alternative
		// reading, "match nothing", turns that into a black frame with no
		// explanation.
		if (mask == 0) {
			into.assign(from.begin(), from.end());
			return into.size();
		}

		return detail::StableFilter(
			from.size(),
			[&](size_t at) { return from[at]; },
			[&](uint32_t index) {
				return index < instances.size() && (instances[index].TagMask & mask) != 0;
			},
			into
		);
	}

	size_t FilterByDistance(
		std::span<const scene::DrawInstance> instances,
		std::span<const uint32_t> from,
		const core::Vector3 &eye,
		float radius,
		std::vector<uint32_t> &into
	) {
		into.clear();

		// Non-positive keeps everything, for `FilterByTag`'s reason: an
		// unconfigured node should be a no-op rather than an empty frame.
		if (radius <= 0.0f) {
			into.assign(from.begin(), from.end());
			return into.size();
		}

		// Squared, because the square root is monotonic and this runs over every
		// instance every frame per view.
		const float limit = radius * radius;

		return detail::StableFilter(
			from.size(),
			[&](size_t at) { return from[at]; },
			[&](uint32_t index) {
				return index < instances.size() &&
					   (instances[index].Frame.Position - eye).MagnitudeSquared() <= limit;
			},
			into
		);
	}

	size_t OrderEntities(
		std::span<const scene::DrawInstance> instances,
		std::span<const uint32_t> from,
		const core::Vector3 &eye,
		std::vector<uint32_t> &into
	) {
		// **`scene::OrderSubset`, not a second copy of the sort.** What a
		// transparent pane looks like is decided in one place; this is the node
		// that applies it to whatever the filters left.
		return scene::OrderSubset(instances, from, eye, into);
	}

	EntityNodeRun RunEntityNode(
		const RenderGraph &graph,
		const Node &node,
		std::span<const scene::DrawInstance> instances,
		const Viewpoint &fallback,
		float aspect,
		EntityFlow &entities,
		Viewpoints &viewpoints,
		RowBounds *kept,
		uint64_t revision,
		const scene::RowFacts *facts,
		const RowsWritten *written,
		const scene::RowRanks *ranks
	) {
		const auto firstResource = [&](std::span<const ResourceId> ids, ResourceKind kind) {
			for (const ResourceId id : ids) {
				const ResourceDesc *resource = graph.FindResourceDesc(id);
				if (resource != nullptr && resource->Kind == kind) {
					return resource->Name;
				}
			}
			return core::Name{};
		};
		const auto viewpointFor = [&](std::span<const ResourceId> reads) {
			Viewpoint viewpoint;
			const core::Name input = firstResource(reads, ResourceKind::Camera);
			return input.IsValid() && viewpoints.Get(input, viewpoint) ? viewpoint : fallback;
		};

		const core::Name cameraOutput = firstResource(node.Writes, ResourceKind::Camera);
		if (cameraOutput.IsValid()) {
			viewpoints.Set(cameraOutput, viewpointFor(node.Reads));
			EntityNodeRun result;
			result.Handled = true;
			return result;
		}

		const core::Name output = firstResource(node.Writes, ResourceKind::Entities);
		const std::string_view kind = node.Kind.Text();
		if (!output.IsValid()) {
			// The render walk offers every per-view node here before the GPU
			// records it. A node producing no entity list belongs to that later
			// half, so it is outside this flow rather than malformed inside it.
			return {};
		}
		if (kind != "entities" && kind != "cull-frustum" && kind != "cull-distance" && kind != "filter-tag" &&
			kind != "order-draw") {
			// The node stays in the graph, runs every frame, and produces
			// nothing. A pipeline missing half its objects looks exactly like
			// one whose cull is too aggressive.
			ENGINE_WARN_EVERY(
				5.0,
				"'{}' is not an entity node this build runs (kind '{}'); it produces nothing",
				node.Name.Text(),
				kind
			);
			return {};
		}

		const core::Name input = firstResource(node.Reads, ResourceKind::Entities);
		std::span<const uint32_t> source = entities.Get(input);
		const bool wholeSource = entities.IsWholeDrawList(input);
		std::vector<uint32_t> aliasedSource;
		if (input == output) {
			aliasedSource.assign(source.begin(), source.end());
			source = aliasedSource;
		}
		std::vector<uint32_t> &into = entities.Open(output);

		EntityNodeRun result;
		result.Handled = true;
		result.Output = output;
		bool wholeOutput = false;
		if (kind == "entities") {
			entities.OpenWhole(output, instances.size());
			wholeOutput = true;
		} else if (kind == "cull-frustum") {
			const std::string *mode = node.Parameter(core::Name("culling"));
			const Viewpoint viewpoint = viewpointFor(node.Reads);
			const auto smallestFor = [&node](const Viewpoint &from, const glm::mat4 &sees) {
				return SmallestSeen::Of(
					sees, from.Height, node.Number(core::Name("smallest"), SMALLEST_PIXELS)
				);
			};
			const auto leaveOut = [&](const SmallestSeen &smallest) {
				if (smallest.Width <= 0.0f) return;
				std::erase_if(into, [&](uint32_t index) {
					return !ShowsWhenSmall(instances[index]) &&
						   smallest.LeavesOut(BoundsOf(instances[index]));
				});
			};
			if (mode != nullptr && *mode == "none") {
				into.assign(source.begin(), source.end());
				wholeOutput = wholeSource;
			} else if (wholeSource) {
				result.BoundedAll = true;
				const glm::mat4 sees = ViewProjectionOf(viewpoint, aspect);
				const Frustum frustum = Frustum::FromViewProjection(sees);
				const SmallestSeen smallest = smallestFor(viewpoint, sees);
				if (kept != nullptr) {
					kept->CullAndBound(
						instances,
						frustum,
						into,
						result.Bounds,
						revision,
						smallest,
						written != nullptr ? *written : RowsWritten{}
					);
				} else {
					CullAndBound(instances, frustum, into, result.Bounds);
					leaveOut(smallest);
				}
			} else {
				const glm::mat4 sees = ViewProjectionOf(viewpoint, aspect);
				FilterByFrustum(instances, source, Frustum::FromViewProjection(sees), into);
				leaveOut(smallestFor(viewpoint, sees));
			}
			// Before the bounds are used, and after they are taken: what the camera
			// leaves out is still part of the world its shadows are fitted to.
			if ((viewpoint.Lens.ShowTags | viewpoint.Lens.HideTags) != 0) {
				std::erase_if(into, [&](uint32_t index) {
					return !scene::CameraDraws(viewpoint.Lens, instances[index].TagMask);
				});
				wholeOutput = false;
			}
		} else if (kind == "cull-distance") {
			const float radius = node.Number(core::Name("radius"), 0.0f);
			const scene::Viewer viewer = ViewerAt(viewpointFor(node.Reads)).Afar();
			FilterByDistance(instances, source, viewer.Position, radius / viewer.DistanceScale(), into);
			wholeOutput = wholeSource && radius <= 0.0f;
		} else if (kind == "filter-tag") {
			const uint32_t mask = node.Integer(core::Name("mask"), 0);
			FilterByTag(instances, source, mask, into);
			wholeOutput = wholeSource && mask == 0;
		} else {
			result.Ordered = true;
			const Viewpoint viewpoint = viewpointFor(node.Reads);
			const scene::Viewer viewer = ViewerAt(viewpoint);
			const std::string *sort = node.Parameter(core::Name("sort"));
			static thread_local std::vector<uint32_t> ranked;
			std::span<const uint32_t> from = source;
			if (ranks != nullptr && ranks->Count() == instances.size()) {
				ENGINE_PROFILE_CAT("draw order.ranks", core::ProfileCategory::Render);
				ranked.assign(source.begin(), source.end());
				ranks->Sort(ranked);
				from = ranked;
			}
			if (sort != nullptr && *sort == "y") {
				result.Opaque = scene::OrderAlong(instances, from, viewpoint.Frame.UpVector(), into, facts);
			} else if (viewer.Back > 0.0f) {
				result.Opaque = scene::OrderAlong(instances, from, viewpoint.Frame.LookVector(), into, facts);
			} else {
				result.Opaque = scene::OrderSubset(instances, from, viewer.Position, into, facts);
			}
		}
		entities.MarkWholeDrawList(output, wholeOutput);

		result.Count = entities.Get(output).size();

		// **Entities in against entities out, per pass.** "Why did half the
		// world stop drawing" is answered by which pass dropped them, and the
		// two counts are already here.
		core::Metrics::Count("graph.entities.out", static_cast<double>(result.Count));
		ENGINE_TRACE(
			"'{}' ({}): {} entities in, {} out", node.Name.Text(), kind, source.size(), result.Count
		);
		return result;
	}
}

// See `RayPoints.hpp`.

#include "RayPoints.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/View.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace engine::render {
	void RayPoints::Choose(const View &view, const core::Vector3 &eye) {
		ENGINE_PROFILE_CAT("ray points choose", core::ProfileCategory::Render);
		ENGINE_DELTA("render.raytrace.points.choose");
		Eye = eye;
		Slack = -1.0f;
		Picks.clear();
		size_t count = 0;
		for (const InstanceGroupView &group : view.Groups)
			count += group.Count();
		if (count <= MAXIMUM_RAY_POINTS) {
			for (uint32_t group = 0; group < view.Groups.size(); ++group)
				for (uint32_t point = 0; point < view.Groups[group].Count(); ++point)
					Picks.push_back({group, point});
			return;
		}
		struct Far {
			float Metres = 0.0f;
			Chosen Which;
		};
		std::vector<Far> all;
		all.reserve(count);
		for (uint32_t group = 0; group < view.Groups.size(); ++group) {
			const InstanceGroupView &held = view.Groups[group];
			const core::Vector3 from = held.Frame.PointToObjectSpace(eye);
			uint32_t at = 0;
			for (const scene::InstanceBlock &block : held.Blocks)
				for (const scene::InstancePoint &point : *block.Points)
					all.push_back({(point.Position - from).Magnitude(), {group, at++}});
		}
		const auto last = all.begin() + ptrdiff_t(MAXIMUM_RAY_POINTS);
		std::nth_element(all.begin(), last, all.end(), [](const Far &a, const Far &b) {
			return a.Metres < b.Metres;
		});
		Slack = last->Metres * 0.125f;
		for (auto each = all.begin(); each != last; ++each)
			Picks.push_back(each->Which);
		// In the order of the points, so that a row mostly keeps its place.
		std::ranges::sort(Picks, [](const Chosen &a, const Chosen &b) {
			return a.Group != b.Group ? a.Group < b.Group : a.Point < b.Point;
		});
	}

	std::span<const scene::DrawInstance> RayPoints::Join(const View &view, uint64_t &revision) {
		revision = view.InstanceRevision;
		if (view.Groups.empty()) {
			if (!Rows.empty()) {
				const uint64_t joined = Joined;
				*this = {};
				Joined = joined;
			}
			return view.Instances;
		}
		ENGINE_PROFILE_CAT("ray points", core::ProfileCategory::Render);
		uint64_t points = view.Groups.size(), groups = 1;
		for (const InstanceGroupView &group : view.Groups) {
			points = scene::MixSignature(points, group.PointsKey);
			groups = scene::MixSignature(scene::MixSignature(groups, group.Source.Id), group.Revision);
			for (const float value :
				 {group.Frame.Position.X,
				  group.Frame.Position.Y,
				  group.Frame.Position.Z,
				  group.Frame.Rotation().x,
				  group.Frame.Rotation().y,
				  group.Frame.Rotation().z,
				  group.Frame.Rotation().w})
				groups = scene::MixSignature(groups, std::bit_cast<uint32_t>(value));
		}
		const core::Vector3 eye = view.VisibilityCameraFrame().Position;
		const bool chosen = points == Points && (Slack < 0.0f || (eye - Eye).Magnitude() <= Slack);
		const bool same = From == view.Instances.data() && Own == view.Instances.size() &&
						  view.InstanceRevision != 0 && OwnRevision == view.InstanceRevision;
		if (same && chosen && groups == Groups) {
			revision = Joined;
			return Rows;
		}
		ENGINE_DELTA("render.raytrace.points.join");
		if (!chosen) Choose(view, eye);
		if (!same) Rows.assign(view.Instances.begin(), view.Instances.end());
		const size_t own = view.Instances.size();
		Rows.resize(own + Picks.size());
		Drawn.assign(Picks.size(), 0);
		parallel::Jobs::For(
			Picks.size(),
			256,
			[&](size_t begin, size_t end) {
				for (size_t at = begin; at < end; ++at)
					Drawn[at] =
						InstancePointRow(view.Groups[Picks[at].Group], Picks[at].Point, Rows[own + at]);
			},
			2048
		);
		size_t to = own;
		for (size_t at = 0; at < Picks.size(); ++at) {
			if (Drawn[at] == 0) continue;
			if (to != own + at) Rows[to] = Rows[own + at];
			++to;
		}
		Rows.resize(to);
		From = view.Instances.data();
		Own = view.Instances.size();
		OwnRevision = view.InstanceRevision;
		Points = points;
		Groups = groups;
		// Rows of a view that says nothing of its own have to be compared as well.
		revision = view.InstanceRevision != 0 ? ++Joined : 0;
		return Rows;
	}
}

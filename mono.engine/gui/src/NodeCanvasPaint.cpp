#include "NodeCanvasPaint.hpp"

#include "TextShapeCache.hpp"

#include <engine/gui/NodeCanvas.hpp>
#include <engine/gui/ShapedText.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::gui::detail {

	namespace {
		using core::Color3;
		using core::Rect;
		using core::Vector2;
		using ecs::Entity;

		constexpr float DEGREES = 57.2957795f;
		// Status text em size and the gap between a node and its status line, in layout pixels.
		constexpr float STATUS_TEXT_SIZE = 11.0f;
		constexpr float STATUS_GAP = 3.0f;
		constexpr float GROUP_TEXT_SIZE = 12.0f;
		// Constant on-screen widths, in screen pixels.
		constexpr float SELECTION_WIDTH = 2.0f;
		constexpr float STATE_WIDTH = 2.0f;
		constexpr float HINT_WIDTH = 1.5f;
		constexpr float PULL_WIDTH = 2.5f;
		// The progress bar's height in layout pixels: it is part of the node.
		constexpr float PROGRESS_HEIGHT = 3.0f;

		const Color3 SELECTED{1.0f, 1.0f, 1.0f};
		const Color3 ACCEPTS{0.30f, 0.85f, 0.45f};
		const Color3 REFUSES{0.92f, 0.30f, 0.30f};
		const Color3 STATUS_IDLE{0.62f, 0.62f, 0.62f};

		float Length(Vector2 vector) {
			return std::sqrt(vector.X * vector.X + vector.Y * vector.Y);
		}

		Rect BoundsOf(const Resolved &resolved) {
			return Rect{resolved.AbsolutePosition, resolved.AbsolutePosition + resolved.AbsoluteSize};
		}

		Rect Inflate(const Rect &rect, float by) {
			return Rect{rect.Min - Vector2{by, by}, rect.Max + Vector2{by, by}};
		}

		DrawCommand Command(DrawKind kind, Entity source, Entity collector, bool spatial, const Rect &clip) {
			DrawCommand command;
			command.Kind = kind;
			command.Source = source;
			command.Collector = collector;
			command.Spatial = spatial;
			command.Clip = clip;
			return command;
		}

		// One straight piece of a wire: a rotated rectangle, lengthened by its
		// own thickness so neighbouring pieces overlap at a bend.
		void Segment(DrawList &out, DrawCommand piece, Vector2 from, Vector2 to, float thickness) {
			const Vector2 delta = to - from;
			const float length = Length(delta);
			if (!(length > 0.0f)) {
				return;
			}
			const Vector2 middle = (from + to) * 0.5f;
			const float half = (length + thickness) * 0.5f;
			piece.Bounds = Rect{
				Vector2{middle.X - half, middle.Y - thickness * 0.5f},
				Vector2{middle.X + half, middle.Y + thickness * 0.5f},
			};
			piece.Rotation = std::atan2(delta.Y, delta.X) * DEGREES;
			out.Commands.push_back(std::move(piece));
		}

		Vector2 Bezier(Vector2 a, Vector2 b, Vector2 c, Vector2 d, float t) {
			const float u = 1.0f - t;
			return a * (u * u * u) + b * (3.0f * u * u * t) + c * (3.0f * u * t * t) + d * (t * t * t);
		}

		// A wire from `from` to `to`, each end leaving along its outward normal.
		// Tessellated by its on-screen length, so a short wire is a few pieces
		// and a long curve stays smooth at any zoom. Off screen, nothing.
		void Curve(
			DrawList &out,
			const DrawCommand &style,
			const NodeCanvasViewport &view,
			Vector2 from,
			Vector2 fromNormal,
			Vector2 to,
			Vector2 toNormal,
			float thickness
		) {
			const float reach = std::clamp(Length(to - from) * 0.5f, 24.0f, 160.0f);
			// A wire running back against its ends' directions bends to the side
			// its far end is on, so it loops round rather than doubling over itself.
			const Vector2 delta = to - from;
			const float along = delta.X * fromNormal.X + delta.Y * fromNormal.Y;
			Vector2 bend{};
			if (along < 0.0f) {
				const Vector2 side{-fromNormal.Y, fromNormal.X};
				const float across = delta.X * side.X + delta.Y * side.Y;
				const float amount = std::min(30.0f + std::abs(along) * 0.25f, 120.0f);
				bend = side * (across < 0.0f ? -amount : amount);
			}
			const Vector2 a = from;
			const Vector2 b = from + fromNormal * reach + bend;
			const Vector2 c = to + toNormal * reach + bend;
			const Vector2 d = to;
			const Rect hull{
				Vector2{std::min({a.X, b.X, c.X, d.X}), std::min({a.Y, b.Y, c.Y, d.Y})},
				Vector2{std::max({a.X, b.X, c.X, d.X}), std::max({a.Y, b.Y, c.Y, d.Y})},
			};
			if (!NodeCanvasShows(view, Inflate(hull, thickness))) {
				return;
			}
			const float screen = (Length(b - a) + Length(c - b) + Length(d - c)) * view.Zoom;
			const int pieces = std::clamp(static_cast<int>(std::ceil(screen / 12.0f)), 2, 32);
			Vector2 previous = a;
			for (int index = 1; index <= pieces; index++) {
				const Vector2 next =
					Bezier(a, b, c, d, static_cast<float>(index) / static_cast<float>(pieces));
				Segment(out, style, previous, next, thickness);
				previous = next;
			}
		}

		// The outward normal of the node edge nearest a port's centre. A port in
		// the middle of its node falls back to the side its direction implies.
		Vector2 PortNormal(const ecs::Store &store, Entity port, NodePortDirection direction) {
			const Vector2 fallback =
				direction == NodePortDirection::Output ? Vector2{1.0f, 0.0f} : Vector2{-1.0f, 0.0f};
			const Resolved *where = store.Get<Resolved>(port);
			const Resolved *node = store.Get<Resolved>(store.ParentOf(port));
			if (where == nullptr || node == nullptr) {
				return fallback;
			}
			const Vector2 centre = where->AbsolutePosition + where->AbsoluteSize * 0.5f;
			const Rect bounds = BoundsOf(*node);
			const std::array<std::pair<float, Vector2>, 4> edges{{
				{centre.X - bounds.Min.X, Vector2{-1.0f, 0.0f}},
				{bounds.Max.X - centre.X, Vector2{1.0f, 0.0f}},
				{centre.Y - bounds.Min.Y, Vector2{0.0f, -1.0f}},
				{bounds.Max.Y - centre.Y, Vector2{0.0f, 1.0f}},
			}};
			const auto nearest =
				std::min_element(edges.begin(), edges.end(), [](const auto &l, const auto &r) {
					return std::abs(l.first) < std::abs(r.first);
				});
			const float inset = std::min(bounds.Width(), bounds.Height()) * 0.25f;
			return std::abs(nearest->first) <= inset ? nearest->second : fallback;
		}

		// A clip in the canvas's own space that cuts nothing; the transform
		// then cuts the command to the canvas on screen.
		Rect Unclipped(const NodeCanvasViewport &view) {
			constexpr float REACH = 1.0e6f;
			const Vector2 middle = view.Bounds.Center();
			return Rect{middle - Vector2{REACH, REACH}, middle + Vector2{REACH, REACH}};
		}

		Vector2 Centre(const Resolved &resolved) {
			return resolved.AbsolutePosition + resolved.AbsoluteSize * 0.5f;
		}

		// One line of small text with its top-left at `at`, `width` wide. Not
		// drawn when the canvas zoom makes it too small to read.
		void Caption(
			DrawList &out,
			const CompileRequest &request,
			DrawCommand run,
			Vector2 at,
			float width,
			const std::string &text,
			const Color3 &colour,
			float size,
			float zoom
		) {
			if (text.empty() || !(width > 0.0f) || size * zoom < 4.0f) {
				return;
			}
			run.Kind = DrawKind::Text;
			run.Bounds = Rect{at, at + Vector2{width, size + 4.0f}};
			run.Text = text;
			run.Tint = colour;
			run.TextSize = std::max(1, static_cast<int32_t>(std::lround(size)));
			run.XAlignment = TextXAlignment::Left;
			run.YAlignment = TextYAlignment::Center;
			run.Truncate = TextTruncate::AtEnd;
			if (request.Fonts != nullptr) {
				run.Shaping = LayoutTextCached(
					*request.Fonts,
					TextShapeRequest{.Text = text, .PixelSize = static_cast<float>(run.TextSize)},
					width,
					false,
					TextTruncate::AtEnd,
					1.0f
				);
				ApplyTextStyles(
					run.Shaping, {}, colour, 0.0f, FontFace::Regular, static_cast<float>(run.TextSize)
				);
			}
			out.Commands.push_back(std::move(run));
		}
	}

	bool NodeCanvasViewportOf(const NodeCanvas &canvas, const Resolved &resolved, NodeCanvasViewport &out) {
		if (!std::isfinite(canvas.Pan.X) || !std::isfinite(canvas.Pan.Y) || !std::isfinite(canvas.Zoom) ||
			!std::isfinite(canvas.MinimumZoom) || !std::isfinite(canvas.MaximumZoom) ||
			!(canvas.Zoom > 0.0f)) {
			return false;
		}
		out.Bounds = BoundsOf(resolved);
		out.Clip = resolved.Clip.Intersection(out.Bounds);
		out.Pan = canvas.Pan;
		out.Zoom = canvas.Zoom;
		return !out.Clip.Empty();
	}

	Vector2 NodeCanvasPoint(const NodeCanvasViewport &view, Vector2 point) {
		return Vector2{
			view.Bounds.Min.X + (point.X - view.Bounds.Min.X - view.Pan.X) * view.Zoom,
			view.Bounds.Min.Y + (point.Y - view.Bounds.Min.Y - view.Pan.Y) * view.Zoom,
		};
	}

	bool NodeCanvasShows(const NodeCanvasViewport &view, const Rect &layout) {
		const Rect screen{NodeCanvasPoint(view, layout.Min), NodeCanvasPoint(view, layout.Max)};
		return screen.Min.X <= view.Clip.Max.X && screen.Max.X >= view.Clip.Min.X &&
			   screen.Min.Y <= view.Clip.Max.Y && screen.Max.Y >= view.Clip.Min.Y;
	}

	NodeCanvasIndex::NodeCanvasIndex(const ecs::Store &store, Entity canvas) {
		std::vector<Entity> pending{canvas};
		while (!pending.empty()) {
			const Entity current = pending.back();
			pending.pop_back();
			store.EachChild(current, [&](Entity child) {
				if (const NodeCanvasNode *node = store.Get<NodeCanvasNode>(child)) {
					if (node->Id.IsValid() && !Nodes.contains(node->Id)) {
						NodeEntry &entry = Nodes[node->Id];
						entry.Node = child;
						store.EachChild(child, [&](Entity grandchild) {
							if (const NodeCanvasPort *port = store.Get<NodeCanvasPort>(grandchild)) {
								entry.Ports.push_back({port->Id, port->Direction, grandchild});
							}
						});
					}
					return;
				}
				if (store.Get<NodeCanvasLink>(child) == nullptr) {
					pending.push_back(child);
				}
			});
		}
	}

	Entity NodeCanvasIndex::Node(core::Name id) const {
		const auto found = Nodes.find(id);
		return found != Nodes.end() ? found->second.Node : ecs::NULL_ENTITY;
	}

	Entity NodeCanvasIndex::Port(core::Name node, core::Name port, NodePortDirection direction) const {
		const auto found = Nodes.find(node);
		if (found == Nodes.end()) {
			return ecs::NULL_ENTITY;
		}
		for (const PortEntry &entry : found->second.Ports) {
			if (entry.Id == port && entry.Direction == direction) {
				return entry.Port;
			}
		}
		return ecs::NULL_ENTITY;
	}

	void EmitNodeCanvasGrid(
		const NodeCanvas &canvas,
		const NodeCanvasViewport &view,
		Entity source,
		Entity collector,
		bool spatial,
		DrawList &out
	) {
		if (!canvas.GridVisible || !std::isfinite(canvas.GridSize) || !(canvas.GridSize > 0.0f)) {
			return;
		}
		// Every fourth line is major. Minor lines go when they would crowd
		// closer than a few pixels; majors stay until they would too.
		constexpr int MAJOR_EVERY = 4;
		const float minor = canvas.GridSize * view.Zoom;
		const bool showMinor = minor >= 6.0f;
		if (!std::isfinite(minor) || minor * MAJOR_EVERY < 6.0f) {
			return;
		}

		DrawCommand line = Command(DrawKind::Rectangle, source, collector, spatial, view.Clip);
		constexpr size_t MAXIMUM_GRID_LINES = 4096;
		const size_t limit = out.Commands.size() + MAXIMUM_GRID_LINES;
		const auto axis = [&](bool vertical) {
			const float boundsMin = vertical ? view.Bounds.Min.X : view.Bounds.Min.Y;
			const float clipMin = vertical ? view.Clip.Min.X : view.Clip.Min.Y;
			const float clipMax = vertical ? view.Clip.Max.X : view.Clip.Max.Y;
			const float pan = vertical ? view.Pan.X : view.Pan.Y;
			const float first = std::floor((pan + (clipMin - boundsMin) / view.Zoom) / canvas.GridSize);
			for (float index = first;; index += 1.0f) {
				const float at = boundsMin + (index * canvas.GridSize - pan) * view.Zoom;
				if (at > clipMax || out.Commands.size() >= limit) {
					break;
				}
				const bool major = std::fmod(std::abs(index), static_cast<float>(MAJOR_EVERY)) == 0.0f;
				if (!major && !showMinor) {
					continue;
				}
				line.Tint = major ? Color3{0.24f, 0.24f, 0.24f} : Color3{0.15f, 0.15f, 0.15f};
				line.Transparency = 0.45f;
				line.Bounds = vertical
								  ? Rect{Vector2{at, view.Clip.Min.Y}, Vector2{at + 1.0f, view.Clip.Max.Y}}
								  : Rect{Vector2{view.Clip.Min.X, at}, Vector2{view.Clip.Max.X, at + 1.0f}};
				out.Commands.push_back(line);
			}
		};
		axis(true);
		axis(false);
	}

	void EmitNodeCanvasLinks(
		const ecs::Store &store,
		Entity canvas,
		const NodeCanvasIndex &index,
		Entity collector,
		const NodeCanvasViewport &view,
		const std::unordered_set<Entity> &moving,
		Vector2 offset,
		const Color3 &groupTint,
		float groupOpacity,
		DrawList &out
	) {
		const bool spatial = store.Get<SpatialCanvas>(collector) != nullptr;
		const Rect open = Unclipped(view);
		store.EachChild(canvas, [&](Entity linkEntity) {
			const NodeCanvasLink *link = store.Get<NodeCanvasLink>(linkEntity);
			if (link == nullptr || link->LineTransparency >= 1.0f || !(link->LineThickness > 0.0f)) {
				return;
			}
			const Entity output = index.Port(link->FromNode, link->FromPort, link->FromDirection);
			const Entity input = index.Port(link->ToNode, link->ToPort, link->ToDirection);
			const Resolved *from = store.Get<Resolved>(output);
			const Resolved *to = store.Get<Resolved>(input);
			if (from == nullptr || to == nullptr || !from->Rendered || !to->Rendered) {
				return;
			}
			DrawCommand style = Command(DrawKind::Rectangle, linkEntity, collector, spatial, open);
			style.Tint = Color3{
				link->LineColor.R * groupTint.R,
				link->LineColor.G * groupTint.G,
				link->LineColor.B * groupTint.B,
			};
			style.Transparency =
				1.0f - (1.0f - std::clamp(link->LineTransparency, 0.0f, 1.0f)) * groupOpacity;
			const auto shift = [&](Entity port) {
				if (moving.empty()) {
					return Vector2{};
				}
				const Entity node = store.ParentOf(port);
				return moving.contains(node) || moving.contains(store.ParentOf(node)) ? offset : Vector2{};
			};
			Curve(
				out,
				style,
				view,
				Centre(*from) + shift(output),
				PortNormal(store, output, link->FromDirection),
				Centre(*to) + shift(input),
				PortNormal(store, input, link->ToDirection),
				std::max(link->LineThickness, 1.0f / view.Zoom)
			);
		});
	}

	void EmitNodeCanvasPullOverlay(
		const ecs::Store &store,
		const CompileRequest &request,
		Entity canvas,
		Entity collector,
		const NodeCanvasViewport &view,
		DrawList &out
	) {
		const bool spatial = store.Get<SpatialCanvas>(collector) != nullptr;
		const float pixel = 1.0f / view.Zoom;
		const Rect open = Unclipped(view);
		if (request.Drag.Canvas == canvas && request.Drag.Boxing) {
			DrawCommand box = Command(DrawKind::Rectangle, canvas, collector, spatial, open);
			box.Bounds = request.Drag.Box;
			box.Tint = SELECTED;
			box.Transparency = 0.94f;
			out.Commands.push_back(box);
			box.Kind = DrawKind::Outline;
			box.Thickness = pixel;
			box.Transparency = 0.5f;
			out.Commands.push_back(box);
		}
		const NodeCanvasWire &wire = request.Wire;
		if (wire.Canvas != canvas) {
			return;
		}

		DrawCommand ring = Command(DrawKind::Outline, canvas, collector, spatial, open);
		ring.Thickness = HINT_WIDTH * pixel;
		ring.Tint = ACCEPTS;
		ring.Transparency = 0.35f;
		for (const Entity port : wire.Compatible) {
			if (const Resolved *where = store.Get<Resolved>(port); where != nullptr && where->Rendered) {
				ring.Bounds = Inflate(BoundsOf(*where), 3.0f * pixel);
				out.Commands.push_back(ring);
			}
		}

		const Color3 colour = !wire.OverPort ? Color3{1.0f, 1.0f, 1.0f} : wire.Accepts ? ACCEPTS : REFUSES;
		if (const Resolved *target = store.Get<Resolved>(wire.Target); target != nullptr && wire.OverPort) {
			ring.Bounds = Inflate(BoundsOf(*target), 3.0f * pixel);
			ring.Thickness = SELECTION_WIDTH * pixel;
			ring.Tint = colour;
			ring.Transparency = 0.0f;
			out.Commands.push_back(ring);
		}

		DrawCommand style = Command(DrawKind::Rectangle, canvas, collector, spatial, open);
		style.Tint = colour;
		Curve(
			out,
			style,
			view,
			wire.From,
			Vector2{1.0f, 0.0f},
			wire.To,
			Vector2{-1.0f, 0.0f},
			PULL_WIDTH * pixel
		);

		if (wire.OverPort && !wire.Accepts && !wire.Reason.empty()) {
			DrawCommand text = Command(DrawKind::Text, canvas, collector, spatial, open);
			const Vector2 pointer = wire.PulledFromOutput ? wire.To : wire.From;
			Caption(
				out,
				request,
				text,
				pointer + Vector2{14.0f, 10.0f} * pixel,
				320.0f * pixel,
				wire.Reason,
				REFUSES,
				STATUS_TEXT_SIZE * pixel,
				view.Zoom
			);
		}
	}

	void EmitNodeCanvasNodeOverlay(
		const ecs::Store &store,
		const CompileRequest &request,
		const std::unordered_set<Entity> &selected,
		Entity node,
		Entity collector,
		const Resolved &resolved,
		float zoom,
		DrawList &out
	) {
		const bool spatial = store.Get<SpatialCanvas>(collector) != nullptr;
		const float pixel = 1.0f / std::max(zoom, 0.01f);
		const Rect bounds = BoundsOf(resolved);
		const Rect clip = resolved.Clip;
		const NodeCanvasNodeStatus *status = store.Get<NodeCanvasNodeStatus>(node);
		const NodeState state = status != nullptr ? status->State : NodeState::Idle;
		const Color3 stateColour = NodeStateColour(state);
		const NodeCanvasNode *policy = store.Get<NodeCanvasNode>(node);

		// A disabled node is veiled so it reads as switched off.
		if (policy != nullptr && !policy->Enabled) {
			DrawCommand veil = Command(DrawKind::Rectangle, node, collector, spatial, clip);
			veil.Bounds = bounds;
			veil.Tint = Color3{0.0f, 0.0f, 0.0f};
			veil.Transparency = 0.45f;
			out.Commands.push_back(veil);
		}

		// A bypassed node draws its route from the bypass input to the bypass
		// output; a route that fails validation is outlined as a failure.
		if (policy != nullptr && policy->BypassMode == NodeBypassMode::Bypass) {
			if (ValidateNodeCanvasBypass(store, node) == NodeBypassResult::Valid) {
				const Resolved *from = nullptr;
				const Resolved *to = nullptr;
				store.EachChild(node, [&](Entity child) {
					const NodeCanvasPort *port = store.Get<NodeCanvasPort>(child);
					if (port == nullptr) return;
					if (port->Id == policy->BypassInput && port->Direction == NodePortDirection::Input)
						from = store.Get<Resolved>(child);
					if (port->Id == policy->BypassOutput && port->Direction == NodePortDirection::Output)
						to = store.Get<Resolved>(child);
				});
				if (from != nullptr && to != nullptr) {
					DrawCommand route = Command(DrawKind::Rectangle, node, collector, spatial, clip);
					route.Tint = NodeStateColour(NodeState::Bypassed);
					Segment(out, route, Centre(*from), Centre(*to), STATE_WIDTH * pixel);
				}
			} else {
				DrawCommand invalid = Command(DrawKind::Outline, node, collector, spatial, clip);
				invalid.Bounds = Inflate(bounds, 6.0f * pixel);
				invalid.Thickness = STATE_WIDTH * pixel;
				invalid.Tint = NodeStateColour(NodeState::Failed);
				out.Commands.push_back(invalid);
			}
		}

		if (state != NodeState::Idle) {
			DrawCommand outline = Command(DrawKind::Outline, node, collector, spatial, clip);
			outline.Bounds = Inflate(bounds, pixel);
			outline.Thickness = STATE_WIDTH * pixel;
			outline.Tint = stateColour;
			out.Commands.push_back(outline);
		}

		const bool isSelected = selected.contains(node);
		if (isSelected) {
			DrawCommand outline = Command(DrawKind::Outline, node, collector, spatial, clip);
			outline.Bounds = Inflate(bounds, (state != NodeState::Idle ? 4.0f : 2.0f) * pixel);
			outline.Thickness = SELECTION_WIDTH * pixel;
			outline.Tint = SELECTED;
			out.Commands.push_back(outline);

			const NodeCanvasNode *authored = store.Get<NodeCanvasNode>(node);
			if (authored != nullptr && authored->Resizable) {
				// An L in the bottom-right corner says the corner can be pulled.
				DrawCommand grip = Command(DrawKind::Rectangle, node, collector, spatial, clip);
				grip.Tint = SELECTED;
				grip.Transparency = 0.4f;
				const float arm = 8.0f * pixel;
				const float thick = 2.0f * pixel;
				const Vector2 corner = bounds.Max - Vector2{3.0f * pixel, 3.0f * pixel};
				grip.Bounds = Rect{corner - Vector2{arm, thick}, corner};
				out.Commands.push_back(grip);
				grip.Bounds = Rect{corner - Vector2{thick, arm}, corner};
				out.Commands.push_back(grip);
			}
		}

		if (status != nullptr && status->Progress >= 0.0f && std::isfinite(status->Progress)) {
			const float amount = std::clamp(status->Progress, 0.0f, 1.0f);
			DrawCommand track = Command(DrawKind::Rectangle, node, collector, spatial, clip);
			track.Bounds = Rect{
				Vector2{bounds.Min.X + 1.0f, bounds.Max.Y - PROGRESS_HEIGHT - 1.0f},
				Vector2{bounds.Max.X - 1.0f, bounds.Max.Y - 1.0f},
			};
			track.Tint = Color3{0.0f, 0.0f, 0.0f};
			track.Transparency = 0.4f;
			out.Commands.push_back(track);
			DrawCommand fill = track;
			fill.Bounds.Max.X = track.Bounds.Min.X + track.Bounds.Width() * amount;
			fill.Tint = state == NodeState::Idle ? NodeStateColour(NodeState::Running) : stateColour;
			fill.Transparency = 0.0f;
			if (fill.Bounds.Width() > 0.0f) {
				out.Commands.push_back(fill);
			}
		}

		if (status != nullptr && !status->Text.empty()) {
			DrawCommand text = Command(DrawKind::Text, node, collector, spatial, clip);
			Caption(
				out,
				request,
				text,
				Vector2{bounds.Min.X, bounds.Max.Y + STATUS_GAP},
				std::max(bounds.Width(), 120.0f),
				status->Text,
				state == NodeState::Idle ? STATUS_IDLE : stateColour,
				STATUS_TEXT_SIZE,
				zoom
			);
		}

		// The hovered port gets a ring, unless a pulled wire is already ringing it.
		if (request.Hovered != ecs::NULL_ENTITY && request.Wire.Canvas == ecs::NULL_ENTITY &&
			store.ParentOf(request.Hovered) == node &&
			store.Get<NodeCanvasPort>(request.Hovered) != nullptr) {
			if (const Resolved *port = store.Get<Resolved>(request.Hovered);
				port != nullptr && port->Rendered) {
				DrawCommand ring = Command(DrawKind::Outline, request.Hovered, collector, spatial, clip);
				ring.Bounds = Inflate(BoundsOf(*port), 2.0f * pixel);
				ring.Thickness = HINT_WIDTH * pixel;
				ring.Tint = SELECTED;
				out.Commands.push_back(ring);
			}
		}
	}

	void EmitNodeCanvasGroupTitle(
		const ecs::Store &store,
		const CompileRequest &request,
		Entity group,
		Entity collector,
		const Resolved &resolved,
		float zoom,
		DrawList &out
	) {
		const NodeCanvasGroup *state = store.Get<NodeCanvasGroup>(group);
		if (state == nullptr || state->Title.empty()) {
			return;
		}
		const bool spatial = store.Get<SpatialCanvas>(collector) != nullptr;
		DrawCommand text = Command(DrawKind::Text, group, collector, spatial, resolved.Clip);
		Caption(
			out,
			request,
			text,
			resolved.AbsolutePosition + Vector2{6.0f, 2.0f},
			resolved.AbsoluteSize.X - 12.0f,
			state->Title,
			Color3{0.85f, 0.85f, 0.85f},
			GROUP_TEXT_SIZE,
			zoom
		);
	}

	namespace {
		// Glyph positions and line metrics are logical pixels, so they scale with
		// the em size the atlas rasterises at. Scaling only `TextSize` drew zoomed
		// glyphs at unzoomed spacing.
		void ScaleShaping(ShapedText &shaping, float zoom) {
			shaping.Advance *= zoom;
			for (ShapedGlyph &glyph : shaping.Glyphs) {
				glyph.X *= zoom;
				glyph.Y *= zoom;
				glyph.AdvanceX *= zoom;
				glyph.AdvanceY *= zoom;
				glyph.PixelSize *= zoom;
			}
			for (ShapedLine &line : shaping.Lines) {
				line.Advance *= zoom;
				line.Baseline *= zoom;
				line.Ascent *= zoom;
				line.Descent *= zoom;
			}
			for (ShapedCaretStop &stop : shaping.CaretStops) {
				stop.X *= zoom;
			}
		}
	}

	void TransformNodeCanvasContent(
		DrawList &out, size_t commandStart, size_t gradientStart, const NodeCanvasViewport &view
	) {
		for (size_t index = commandStart; index < out.Commands.size(); index++) {
			DrawCommand &command = out.Commands[index];
			command.Bounds =
				Rect{NodeCanvasPoint(view, command.Bounds.Min), NodeCanvasPoint(view, command.Bounds.Max)};
			// Canvas content is laid out unclipped by anything outside the
			// canvas, so every clip here is one of its own, in its own space:
			// moved by the pan and zoom, then cut to the canvas on screen.
			command.Clip =
				Rect{NodeCanvasPoint(view, command.Clip.Min), NodeCanvasPoint(view, command.Clip.Max)}
					.Intersection(view.Clip);
			command.Thickness *= view.Zoom;
			command.CornerRadius *= view.Zoom;
			command.Tile = command.Tile * view.Zoom;
			if (command.TextSize > 0) {
				command.TextSize =
					std::max(1, static_cast<int32_t>(std::lround(command.TextSize * view.Zoom)));
				ScaleShaping(command.Shaping, view.Zoom);
			}
		}
		const auto first = out.Commands.begin() + static_cast<ptrdiff_t>(commandStart);
		out.Commands.erase(
			std::remove_if(
				first, out.Commands.end(), [](const DrawCommand &command) { return command.Clip.Empty(); }
			),
			out.Commands.end()
		);

		for (size_t index = gradientStart; index < out.Gradients.size(); index++) {
			DrawGradient &gradient = out.Gradients[index];
			gradient.Origin = NodeCanvasPoint(view, gradient.Origin);
			gradient.Axis = gradient.Axis * view.Zoom;
		}
	}

	Color3 NodeStateColour(NodeState state) {
		switch (state) {
		case NodeState::Idle:
			return Color3{0.45f, 0.45f, 0.45f};
		case NodeState::Running:
			return Color3{0.30f, 0.64f, 1.0f};
		case NodeState::Succeeded:
			return Color3{0.24f, 0.81f, 0.43f};
		case NodeState::Warning:
			return Color3{0.90f, 0.69f, 0.19f};
		case NodeState::Failed:
			return Color3{0.90f, 0.28f, 0.30f};
		case NodeState::Bypassed:
			return Color3{0.55f, 0.55f, 0.55f};
		}
		return Color3{0.45f, 0.45f, 0.45f};
	}
}

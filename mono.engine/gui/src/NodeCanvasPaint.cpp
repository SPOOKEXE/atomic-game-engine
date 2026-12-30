#include "NodeCanvasPaint.hpp"

#include "NodeCanvasChrome.hpp"
#include "TextShapeCache.hpp"

#include <engine/gui/Layout.hpp>
#include <engine/gui/NodeCanvas.hpp>
#include <engine/gui/ShapeGeometry.hpp>
#include <engine/gui/ShapedText.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace engine::gui::detail {

	namespace {
		using core::Color3;
		using core::Rect;
		using core::Vector2;
		using ecs::Entity;

		constexpr float DEGREES = 57.2957795f;
		constexpr float PI = 3.14159265f;
		// Status text em size and the gap between a node and its status line, in layout pixels.
		constexpr float STATUS_TEXT_SIZE = 11.0f;
		constexpr float STATUS_GAP = 4.0f;
		constexpr float GROUP_TEXT_SIZE = 12.0f;
		// Constant on-screen widths, in screen pixels.
		constexpr float SELECTION_WIDTH = 1.8f;
		constexpr float STATE_WIDTH = 1.5f;
		constexpr float HINT_WIDTH = 1.5f;
		constexpr float PULL_WIDTH = 2.5f;
		// The progress bar's height in layout pixels: it is part of the node.
		constexpr float PROGRESS_HEIGHT = 3.0f;
		// Wire furniture, in layout pixels.
		constexpr float DASH = 7.0f;
		constexpr float DASH_GAP = 6.0f;
		constexpr float WAYPOINT_RADIUS = 4.5f;
		constexpr float INSERT_RADIUS = 11.0f;
		constexpr float VALUE_TEXT_SIZE = 11.0f;
		constexpr float VALUE_HEIGHT = 18.0f;
		// A wire shorter than this has no room for its insert button.
		constexpr float INSERT_ROOM = 72.0f;

		const Color3 SELECTED{1.0f, 1.0f, 1.0f};
		const Color3 ACCEPTS{0.30f, 0.85f, 0.45f};
		const Color3 REFUSES{0.95f, 0.33f, 0.35f};
		const Color3 STATUS_IDLE{0.55f, 0.57f, 0.60f};
		const Color3 TAG_FILL{0.055f, 0.06f, 0.07f};

		float Length(Vector2 vector) {
			return std::sqrt(vector.X * vector.X + vector.Y * vector.Y);
		}

		Vector2 Normalised(Vector2 vector) {
			const float length = Length(vector);
			return length > 0.0f ? vector * (1.0f / length) : Vector2{};
		}

		Rect PaintBoundsOf(const Resolved &resolved) {
			return Rect{resolved.AbsolutePosition, resolved.AbsolutePosition + resolved.AbsoluteSize};
		}

		Vector2 Bezier(Vector2 a, Vector2 b, Vector2 c, Vector2 d, float t) {
			const float u = 1.0f - t;
			return a * (u * u * u) + b * (3.0f * u * u * t) + c * (3.0f * u * t * t) + d * (t * t * t);
		}

		Color3 Mixed(const Color3 &from, const Color3 &to, float amount) {
			return Color3{
				from.R + (to.R - from.R) * amount,
				from.G + (to.G - from.G) * amount,
				from.B + (to.B - from.B) * amount,
			};
		}

		// Samples one cubic into `points`, skipping its first point, which the
		// previous piece already added.
		void SampleCubic(std::vector<Vector2> &points, Vector2 a, Vector2 b, Vector2 c, Vector2 d) {
			const float hull = Length(b - a) + Length(c - b) + Length(d - c);
			const int pieces = std::clamp(static_cast<int>(std::ceil(hull / 10.0f)), 4, 40);
			for (int index = 1; index <= pieces; index++) {
				points.push_back(Bezier(a, b, c, d, static_cast<float>(index) / static_cast<float>(pieces)));
			}
		}

		// The two inner control points of a wire leaving `from` along its
		// normal and arriving at `to` against its own, bent to the side its far
		// end is on when it has to run back against its ends' directions.
		std::pair<Vector2, Vector2>
		EndControls(Vector2 from, Vector2 fromNormal, Vector2 to, Vector2 toNormal) {
			const float reach = std::clamp(Length(to - from) * 0.5f, 24.0f, 160.0f);
			const Vector2 delta = to - from;
			const float along = delta.X * fromNormal.X + delta.Y * fromNormal.Y;
			Vector2 bend{};
			if (along < 0.0f) {
				const Vector2 side{-fromNormal.Y, fromNormal.X};
				const float across = delta.X * side.X + delta.Y * side.Y;
				const float amount = std::min(30.0f + std::abs(along) * 0.25f, 120.0f);
				bend = side * (across < 0.0f ? -amount : amount);
			}
			return {from + fromNormal * reach + bend, to + toNormal * reach + bend};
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
			const Rect bounds = PaintBoundsOf(*node);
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

		Vector2 PaintCentre(const Resolved &resolved) {
			return resolved.AbsolutePosition + resolved.AbsoluteSize * 0.5f;
		}

		// A pulled wire: a single cubic from one end to the other.
		void PullCurve(DrawList &out, const DrawCommand &style, Vector2 from, Vector2 to, float thickness) {
			const auto [b, c] = EndControls(from, Vector2{1.0f, 0.0f}, to, Vector2{-1.0f, 0.0f});
			std::vector<Vector2> points{from};
			SampleCubic(points, from, b, c, to);
			NodeCanvasPolyline(out, style, points, thickness);
		}

		// The point `fraction` of the way along a polyline, by length.
		Vector2
		AlongWire(const std::vector<Vector2> &points, const std::vector<float> &lengths, float fraction) {
			const float target = lengths.back() * std::clamp(fraction, 0.0f, 1.0f);
			const auto upper = std::lower_bound(lengths.begin(), lengths.end(), target);
			const size_t index = static_cast<size_t>(std::max<ptrdiff_t>(upper - lengths.begin(), 1));
			const float span = lengths[index] - lengths[index - 1];
			const float local = span > 0.0f ? (target - lengths[index - 1]) / span : 0.0f;
			return points[index - 1] + (points[index] - points[index - 1]) * local;
		}

		// A rounded tag carrying a wire's value, centred on `at`.
		void ValueTag(
			DrawList &out,
			const CompileRequest &request,
			DrawCommand base,
			Vector2 at,
			const std::string &text,
			const Color3 &edge,
			float zoom
		) {
			const float width =
				std::min(NodeCanvasTextWidth(request, text, VALUE_TEXT_SIZE, FontFace::Code) + 14.0f, 180.0f);
			const Rect box{
				at - Vector2{width * 0.5f, VALUE_HEIGHT * 0.5f},
				at + Vector2{width * 0.5f, VALUE_HEIGHT * 0.5f}
			};
			base.Kind = DrawKind::Rectangle;
			base.Bounds = box;
			base.CornerRadius = VALUE_HEIGHT * 0.5f;
			base.Tint = TAG_FILL;
			base.Transparency = 0.04f;
			out.Commands.push_back(base);
			base.Kind = DrawKind::Outline;
			base.Thickness = 1.0f;
			base.Tint = edge;
			base.Transparency = 0.45f;
			out.Commands.push_back(base);
			NodeCanvasText(
				out,
				request,
				base,
				Rect{box.Min + Vector2{7.0f, 0.0f}, box.Max - Vector2{7.0f, 0.0f}},
				text,
				Color3{0.91f, 0.93f, 0.95f},
				VALUE_TEXT_SIZE,
				FontFace::Code,
				TextXAlignment::Center,
				zoom
			);
		}

		// The `+` a press splices a node into the wire with.
		void InsertButton(DrawList &out, DrawCommand base, Vector2 at, float zoom) {
			base.Key = std::string(NODE_CANVAS_INSERT_KEY);
			base.Kind = DrawKind::Rectangle;
			base.Bounds =
				Rect{at - Vector2{INSERT_RADIUS, INSERT_RADIUS}, at + Vector2{INSERT_RADIUS, INSERT_RADIUS}};
			base.CornerRadius = INSERT_RADIUS;
			base.Tint = Color3{0.035f, 0.038f, 0.045f};
			base.Transparency = 0.0f;
			out.Commands.push_back(base);
			base.Kind = DrawKind::Outline;
			base.Thickness = 1.2f;
			base.Tint = Color3{1.0f, 1.0f, 1.0f};
			base.Transparency = 0.62f;
			out.Commands.push_back(base);
			base.Kind = DrawKind::Rectangle;
			base.CornerRadius = 0.0f;
			base.Transparency = 0.12f;
			const float arm = 5.0f;
			const float stroke = std::max(1.4f, 1.0f / zoom);
			NodeCanvasSegment(out, base, at - Vector2{arm, 0.0f}, at + Vector2{arm, 0.0f}, stroke);
			NodeCanvasSegment(out, base, at - Vector2{0.0f, arm}, at + Vector2{0.0f, arm}, stroke);
		}
	}

	// --- shared drawing pieces ----------------------------------------------

	DrawCommand
	NodeCanvasCommand(DrawKind kind, Entity source, Entity collector, bool spatial, const Rect &clip) {
		DrawCommand command;
		command.Kind = kind;
		command.Source = source;
		command.Collector = collector;
		command.Spatial = spatial;
		command.Clip = clip;
		return command;
	}

	void NodeCanvasSegment(DrawList &out, DrawCommand piece, Vector2 from, Vector2 to, float thickness) {
		const Vector2 delta = to - from;
		const float length = Length(delta);
		if (!(length > 0.0f)) {
			return;
		}
		const Vector2 middle = (from + to) * 0.5f;
		const float half = (length + thickness) * 0.5f;
		piece.Kind = DrawKind::Rectangle;
		piece.Bounds = Rect{
			Vector2{middle.X - half, middle.Y - thickness * 0.5f},
			Vector2{middle.X + half, middle.Y + thickness * 0.5f},
		};
		piece.CornerRadius = 0.0f;
		piece.Rotation = std::atan2(delta.Y, delta.X) * DEGREES;
		out.Commands.push_back(std::move(piece));
	}

	void NodeCanvasPolyline(
		DrawList &out, const DrawCommand &piece, std::span<const Vector2> points, float thickness
	) {
		for (size_t index = 1; index < points.size(); index++) {
			NodeCanvasSegment(out, piece, points[index - 1], points[index], thickness);
		}
	}

	void NodeCanvasArc(
		DrawList &out,
		const DrawCommand &piece,
		Vector2 centre,
		float radius,
		float start,
		float sweep,
		float thickness
	) {
		const int pieces = std::clamp(static_cast<int>(std::ceil(std::abs(sweep) / (PI / 8.0f))), 2, 24);
		Vector2 previous = centre + Vector2{std::cos(start), std::sin(start)} * radius;
		for (int index = 1; index <= pieces; index++) {
			const float angle = start + sweep * static_cast<float>(index) / static_cast<float>(pieces);
			const Vector2 next = centre + Vector2{std::cos(angle), std::sin(angle)} * radius;
			NodeCanvasSegment(out, piece, previous, next, thickness);
			previous = next;
		}
	}

	void NodeCanvasText(
		DrawList &out,
		const CompileRequest &request,
		DrawCommand run,
		const Rect &box,
		std::string_view text,
		const Color3 &colour,
		float size,
		FontFace font,
		TextXAlignment alignment,
		float zoom,
		float transparency
	) {
		if (text.empty() || !(box.Width() > 0.0f) || size * zoom < 4.0f) {
			return;
		}
		run.Kind = DrawKind::Text;
		run.Bounds = box;
		run.Rotation = 0.0f;
		run.CornerRadius = 0.0f;
		run.Text = std::string(text);
		run.Tint = colour;
		run.Transparency = transparency;
		run.TextSize = std::max(1, static_cast<int32_t>(std::lround(size)));
		run.Font = font;
		run.XAlignment = alignment;
		run.YAlignment = TextYAlignment::Center;
		run.Truncate = TextTruncate::AtEnd;
		if (request.Fonts != nullptr) {
			run.Shaping = LayoutTextCached(
				*request.Fonts,
				TextShapeRequest{.Text = text, .Role = font, .PixelSize = static_cast<float>(run.TextSize)},
				box.Width(),
				false,
				TextTruncate::AtEnd,
				1.0f
			);
			ApplyTextStyles(run.Shaping, {}, colour, transparency, font, static_cast<float>(run.TextSize));
		}
		out.Commands.push_back(std::move(run));
	}

	float
	NodeCanvasTextWidth(const CompileRequest &request, std::string_view text, float size, FontFace font) {
		if (text.empty()) {
			return 0.0f;
		}
		if (request.Fonts != nullptr) {
			const float advance = ShapedAdvanceCached(
				*request.Fonts, TextShapeRequest{.Text = text, .Role = font, .PixelSize = size}
			);
			if (advance > 0.0f) {
				return advance;
			}
		}
		return static_cast<float>(text.size()) * size * AVERAGE_ADVANCE;
	}

	Rect NodeCanvasInflate(const Rect &rect, float by) {
		return Rect{rect.Min - Vector2{by, by}, rect.Max + Vector2{by, by}};
	}

	// --- viewport -----------------------------------------------------------

	bool NodeCanvasViewportOf(const NodeCanvas &canvas, const Resolved &resolved, NodeCanvasViewport &out) {
		if (!std::isfinite(canvas.Pan.X) || !std::isfinite(canvas.Pan.Y) || !std::isfinite(canvas.Zoom) ||
			!std::isfinite(canvas.MinimumZoom) || !std::isfinite(canvas.MaximumZoom) ||
			!(canvas.Zoom > 0.0f)) {
			return false;
		}
		out.Bounds = PaintBoundsOf(resolved);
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

	// --- grid ---------------------------------------------------------------

	void EmitNodeCanvasGrid(
		const NodeCanvas &canvas,
		const NodeCanvasStyle *style,
		const NodeCanvasViewport &view,
		Entity source,
		Entity collector,
		bool spatial,
		DrawList &out
	) {
		if (!canvas.GridVisible || !std::isfinite(canvas.GridSize) || !(canvas.GridSize > 0.0f)) {
			return;
		}
		// Every fourth mark is major. Minor marks go when they would crowd
		// closer than a few pixels; majors stay until they would too.
		constexpr int MAJOR_EVERY = 4;
		const float minor = canvas.GridSize * view.Zoom;
		const bool dotsWanted = style != nullptr && style->GridStyle == NodeGridStyle::Dots;
		const bool showMinor = minor >= (dotsWanted ? 14.0f : 8.0f);
		if (!std::isfinite(minor) || minor * MAJOR_EVERY < 8.0f) {
			return;
		}
		const bool dots = dotsWanted;
		const Color3 colour = style != nullptr ? style->GridColor : Color3{1.0f, 1.0f, 1.0f};
		const float clear = style != nullptr ? std::clamp(style->GridTransparency, 0.0f, 1.0f) : 0.88f;
		if (clear >= 1.0f) {
			return;
		}
		// The major marks keep a third of what the minor ones let through.
		const float majorClear = clear * 0.75f;

		DrawCommand mark = NodeCanvasCommand(DrawKind::Rectangle, source, collector, spatial, view.Clip);
		mark.Tint = colour;
		constexpr size_t MAXIMUM_GRID_MARKS = 6144;
		const size_t limit = out.Commands.size() + MAXIMUM_GRID_MARKS;
		const auto first = [&](bool vertical) {
			const float boundsMin = vertical ? view.Bounds.Min.X : view.Bounds.Min.Y;
			const float clipMin = vertical ? view.Clip.Min.X : view.Clip.Min.Y;
			const float pan = vertical ? view.Pan.X : view.Pan.Y;
			return std::floor((pan + (clipMin - boundsMin) / view.Zoom) / canvas.GridSize);
		};
		const auto at = [&](bool vertical, float index) {
			const float boundsMin = vertical ? view.Bounds.Min.X : view.Bounds.Min.Y;
			const float pan = vertical ? view.Pan.X : view.Pan.Y;
			return boundsMin + (index * canvas.GridSize - pan) * view.Zoom;
		};
		const auto isMajor = [](float index) {
			return std::fmod(std::abs(index), static_cast<float>(MAJOR_EVERY)) == 0.0f;
		};

		if (dots) {
			// The indices along one axis that are on screen and `offset` past a multiple of `every`.
			struct Span {
				float First = 0.0f;
				float Count = 0.0f;
			};
			const auto span = [&](bool vertical, float every, float offset) {
				const float from = first(vertical);
				const float clipMax = vertical ? view.Clip.Max.X : view.Clip.Max.Y;
				const float start = from + std::fmod(std::fmod(offset - from, every) + every, every);
				const float room = (clipMax - at(vertical, start)) / (minor * every);
				return Span{start, room >= 0.0f ? std::floor(room) + 1.0f : 0.0f};
			};
			const auto marks = [&](float radius,
								   float transparency,
								   float columnEvery,
								   float columnOffset,
								   float rowEvery,
								   float rowOffset) {
				const Span columns = span(true, columnEvery, columnOffset);
				const Span rows = span(false, rowEvery, rowOffset);
				if (!(columns.Count > 0.0f) || !(rows.Count > 0.0f)) {
					return;
				}
				mark.Kind = DrawKind::Marks;
				mark.Transparency = transparency;
				// Square, not rounded: at two pixels nobody sees the corners.
				mark.Thickness = radius * 2.0f;
				mark.Tile = Vector2{minor * columnEvery, minor * rowEvery};
				const Vector2 corner{at(true, columns.First) - radius, at(false, rows.First) - radius};
				mark.Bounds = Rect{
					corner,
					corner + Vector2{
								 mark.Tile.X * (columns.Count - 1.0f) + mark.Thickness,
								 mark.Tile.Y * (rows.Count - 1.0f) + mark.Thickness,
							 },
				};
				out.Commands.push_back(mark);
			};
			// Minor marks go too when there are more than a painter takes, so a
			// very large canvas has a coarser grid and never half of one.
			const float seen = span(true, 1.0f, 0.0f).Count * span(false, 1.0f, 0.0f).Count;
			if (showMinor && seen <= static_cast<float>(MAXIMUM_MARKS)) {
				// Every mark but the majors, in sets that have no mark in common.
				constexpr float MINOR_RADIUS = 0.9f;
				marks(MINOR_RADIUS, clear, 1.0f, 0.0f, 2.0f, 1.0f);
				marks(MINOR_RADIUS, clear, 1.0f, 0.0f, 4.0f, 2.0f);
				marks(MINOR_RADIUS, clear, 2.0f, 1.0f, 4.0f, 0.0f);
				marks(MINOR_RADIUS, clear, 4.0f, 2.0f, 4.0f, 0.0f);
			}
			float every = MAJOR_EVERY;
			while (span(true, every, 0.0f).Count * span(false, every, 0.0f).Count >
				   static_cast<float>(MAXIMUM_MARKS)) {
				every *= 2.0f;
			}
			marks(1.3f, majorClear, every, 0.0f, every, 0.0f);
			return;
		}

		const auto axis = [&](bool vertical) {
			const float clipMax = vertical ? view.Clip.Max.X : view.Clip.Max.Y;
			for (float index = first(vertical);; index += 1.0f) {
				const float line = at(vertical, index);
				if (line > clipMax || out.Commands.size() >= limit) {
					break;
				}
				const bool major = isMajor(index);
				if (!major && !showMinor) {
					continue;
				}
				mark.Transparency = major ? majorClear : clear;
				mark.Bounds =
					vertical ? Rect{Vector2{line, view.Clip.Min.Y}, Vector2{line + 1.0f, view.Clip.Max.Y}}
							 : Rect{Vector2{view.Clip.Min.X, line}, Vector2{view.Clip.Max.X, line + 1.0f}};
				out.Commands.push_back(mark);
			}
		};
		axis(true);
		axis(false);
	}

	// --- wires --------------------------------------------------------------

	bool NodeCanvasLinkPath(
		const ecs::Store &store,
		const NodeCanvasIndex &index,
		Entity linkEntity,
		const std::unordered_set<Entity> &moving,
		Vector2 offset,
		std::vector<Vector2> &points
	) {
		points.clear();
		const NodeCanvasLink *link = store.Get<NodeCanvasLink>(linkEntity);
		if (link == nullptr) {
			return false;
		}
		const Entity output = index.Port(link->FromNode, link->FromPort, link->FromDirection);
		const Entity input = index.Port(link->ToNode, link->ToPort, link->ToDirection);
		const Resolved *from = store.Get<Resolved>(output);
		const Resolved *to = store.Get<Resolved>(input);
		if (from == nullptr || to == nullptr || !from->Rendered || !to->Rendered) {
			return false;
		}
		const auto shift = [&](Entity port) {
			if (moving.empty()) {
				return Vector2{};
			}
			const Entity node = store.ParentOf(port);
			return moving.contains(node) || moving.contains(store.ParentOf(node)) ? offset : Vector2{};
		};
		const Vector2 start = PaintCentre(*from) + shift(output);
		const Vector2 end = PaintCentre(*to) + shift(input);
		const Vector2 startNormal = PortNormal(store, output, link->FromDirection);
		const Vector2 endNormal = PortNormal(store, input, link->ToDirection);

		// Waypoints are in the canvas's node coordinates, which is the space
		// the canvas's own children are positioned in.
		std::vector<Vector2> via;
		const Resolved *canvas = store.Get<Resolved>(store.ParentOf(linkEntity));
		const Vector2 origin = canvas != nullptr ? canvas->AbsolutePosition : Vector2{};
		store.EachChild(linkEntity, [&](Entity child) {
			if (const NodeCanvasWaypoint *waypoint = store.Get<NodeCanvasWaypoint>(child)) {
				via.push_back(origin + waypoint->Position);
			}
		});

		const NodeCanvasLinkStyle *style = store.Get<NodeCanvasLinkStyle>(linkEntity);
		const NodeLinkRoute route = style != nullptr ? style->Route : NodeLinkRoute::Bezier;
		points.push_back(start);
		if (route == NodeLinkRoute::Straight) {
			points.insert(points.end(), via.begin(), via.end());
			points.push_back(end);
			return true;
		}
		if (route == NodeLinkRoute::Orthogonal) {
			// A short stub out of each port, then elbows between successive
			// points: across to the middle, down, across.
			constexpr float STUB = 16.0f;
			std::vector<Vector2> stops{start + startNormal * STUB};
			stops.insert(stops.end(), via.begin(), via.end());
			stops.push_back(end + endNormal * STUB);
			points.push_back(stops.front());
			for (size_t at = 1; at < stops.size(); at++) {
				const Vector2 a = stops[at - 1];
				const Vector2 b = stops[at];
				const float middle = (a.X + b.X) * 0.5f;
				points.push_back(Vector2{middle, a.Y});
				points.push_back(Vector2{middle, b.Y});
				points.push_back(b);
			}
			points.push_back(end);
			return true;
		}
		if (via.empty()) {
			const auto [b, c] = EndControls(start, startNormal, end, endNormal);
			SampleCubic(points, start, b, c, end);
			return true;
		}
		// Through waypoints: one cubic per stretch, each interior point's
		// tangent along the line from its neighbours, so the wire passes
		// through smoothly. The ends leave and enter along their ports.
		std::vector<Vector2> stops{start};
		stops.insert(stops.end(), via.begin(), via.end());
		stops.push_back(end);
		std::vector<Vector2> tangents(stops.size());
		tangents.front() = startNormal;
		tangents.back() = endNormal * -1.0f;
		for (size_t at = 1; at + 1 < stops.size(); at++) {
			tangents[at] = Normalised(stops[at + 1] - stops[at - 1]);
		}
		for (size_t at = 1; at < stops.size(); at++) {
			const Vector2 a = stops[at - 1];
			const Vector2 d = stops[at];
			const float reach = std::clamp(Length(d - a) * 0.4f, 12.0f, 140.0f);
			SampleCubic(points, a, a + tangents[at - 1] * reach, d - tangents[at] * reach, d);
		}
		return true;
	}

	void EmitNodeCanvasLinks(
		const ecs::Store &store,
		const CompileRequest &request,
		Entity canvas,
		const NodeCanvasIndex &index,
		Entity collector,
		const NodeCanvasViewport &view,
		const std::unordered_set<Entity> &moving,
		Vector2 offset,
		const Color3 &groupTint,
		float groupOpacity,
		std::unordered_set<Entity> &linked,
		NodeCanvasLinkPass pass,
		DrawList &out
	) {
		const bool spatial = store.Get<SpatialCanvas>(collector) != nullptr;
		const Rect open = Unclipped(view);
		const float pixel = 1.0f / view.Zoom;
		const bool wires = pass == NodeCanvasLinkPass::Wires;
		const bool furnished = view.Zoom >= 0.45f;
		std::vector<Vector2> points;
		std::vector<float> lengths;
		const auto tinted = [&](const Color3 &colour) {
			return Color3{colour.R * groupTint.R, colour.G * groupTint.G, colour.B * groupTint.B};
		};
		store.EachChild(canvas, [&](Entity linkEntity) {
			const NodeCanvasLink *link = store.Get<NodeCanvasLink>(linkEntity);
			if (link == nullptr || link->LineTransparency >= 1.0f || !(link->LineThickness > 0.0f)) {
				return;
			}
			if (!NodeCanvasLinkPath(store, index, linkEntity, moving, offset, points) || points.size() < 2) {
				return;
			}
			const Entity output = index.Port(link->FromNode, link->FromPort, link->FromDirection);
			const Entity input = index.Port(link->ToNode, link->ToPort, link->ToDirection);
			linked.insert(output);
			linked.insert(input);

			Rect hull{points.front(), points.front()};
			for (const Vector2 &point : points) {
				hull.Min = Vector2{std::min(hull.Min.X, point.X), std::min(hull.Min.Y, point.Y)};
				hull.Max = Vector2{std::max(hull.Max.X, point.X), std::max(hull.Max.Y, point.Y)};
			}
			if (!NodeCanvasShows(view, NodeCanvasInflate(hull, INSERT_RADIUS + VALUE_HEIGHT))) {
				return;
			}

			const NodeCanvasLinkStyle *style = store.Get<NodeCanvasLinkStyle>(linkEntity);
			const bool hovered =
				request.Hovered == linkEntity ||
				(request.Hovered != ecs::NULL_ENTITY && store.ParentOf(request.Hovered) == linkEntity);
			// Colours at each end: the ports' own dots when the wire blends,
			// otherwise its line colour throughout.
			Color3 fromColour = link->LineColor;
			Color3 toColour = link->LineColor;
			if (style != nullptr && style->BlendPortColors) {
				if (const Background *dot = store.Get<Background>(output)) {
					fromColour = dot->Color;
				}
				if (const Background *dot = store.Get<Background>(input)) {
					toColour = dot->Color;
				}
			}
			const float clear = 1.0f - (1.0f - std::clamp(link->LineTransparency, 0.0f, 1.0f)) * groupOpacity;
			const float thickness = std::max(link->LineThickness * (hovered ? 1.6f : 1.0f), pixel);

			lengths.assign(1, 0.0f);
			for (size_t at = 1; at < points.size(); at++) {
				lengths.push_back(lengths.back() + Length(points[at] - points[at - 1]));
			}
			const float total = lengths.back();

			DrawCommand piece = NodeCanvasCommand(DrawKind::Rectangle, linkEntity, collector, spatial, open);
			piece.Transparency = clear;
			const bool dashed = style != nullptr && style->Dashed;
			const bool blended = !(fromColour == toColour);
			if (!blended) {
				piece.Tint = tinted(fromColour);
			}
			for (size_t at = 1; wires && at < points.size(); at++) {
				const Vector2 a = points[at - 1];
				const Vector2 b = points[at];
				if (blended) {
					const float middle = total > 0.0f ? (lengths[at - 1] + lengths[at]) * 0.5f / total : 0.0f;
					piece.Tint = tinted(Mixed(fromColour, toColour, middle));
				}
				if (!dashed) {
					NodeCanvasSegment(out, piece, a, b, thickness);
					continue;
				}
				// An unseen solid stroke under the dashes, so a press in a gap
				// still lands on the wire.
				DrawCommand under = piece;
				under.Transparency = 1.0f;
				NodeCanvasSegment(out, under, a, b, thickness);
				// Dashes run on along the whole wire, not restarting per piece.
				const float span = lengths[at] - lengths[at - 1];
				const float period = DASH + DASH_GAP;
				float from = lengths[at - 1];
				while (from < lengths[at]) {
					const float phase = std::fmod(from, period);
					const float until = phase < DASH ? std::min(from + (DASH - phase), lengths[at])
													 : std::min(from + (period - phase), lengths[at]);
					if (phase < DASH && span > 0.0f) {
						const Vector2 dashFrom = a + (b - a) * ((from - lengths[at - 1]) / span);
						const Vector2 dashTo = a + (b - a) * ((until - lengths[at - 1]) / span);
						NodeCanvasSegment(out, piece, dashFrom, dashTo, thickness);
					}
					from = until + 1.0e-4f;
				}
			}

			if (wires || !furnished) {
				return;
			}

			// Waypoints: a dot in the wire's colour, ringed so it reads over it.
			const Resolved *canvasResolved = store.Get<Resolved>(canvas);
			const Vector2 origin = canvasResolved != nullptr ? canvasResolved->AbsolutePosition : Vector2{};
			std::vector<Vector2> valueAt;
			std::vector<Vector2> waypointsAt;
			const bool showValue = style != nullptr && style->ShowValue && !style->ValueText.empty();
			store.EachChild(linkEntity, [&](Entity child) {
				const NodeCanvasWaypoint *waypoint = store.Get<NodeCanvasWaypoint>(child);
				if (waypoint == nullptr) {
					return;
				}
				const Vector2 at = origin + waypoint->Position;
				waypointsAt.push_back(at);
				const float radius = WAYPOINT_RADIUS * (request.Hovered == child ? 1.35f : 1.0f);
				DrawCommand dot = NodeCanvasCommand(DrawKind::Rectangle, child, collector, spatial, open);
				dot.Bounds = Rect{
					at - Vector2{radius + 1.5f, radius + 1.5f}, at + Vector2{radius + 1.5f, radius + 1.5f}
				};
				dot.CornerRadius = radius + 1.5f;
				dot.Tint = Color3{0.0f, 0.0f, 0.0f};
				out.Commands.push_back(dot);
				dot.Bounds = Rect{at - Vector2{radius, radius}, at + Vector2{radius, radius}};
				dot.CornerRadius = radius;
				dot.Tint = tinted(link->LineColor);
				out.Commands.push_back(dot);
				if (showValue && waypoint->ShowValue) {
					valueAt.push_back(at - Vector2{0.0f, VALUE_HEIGHT * 0.5f + radius + 4.0f});
				}
			});

			// A wire too short for its `+` and its value tag both keeps the tag.
			const bool tagged = showValue && valueAt.empty();
			const bool insertable = style != nullptr && style->ShowInsertButton &&
									total >= (tagged ? INSERT_ROOM * 2.0f : INSERT_ROOM);
			if (showValue && valueAt.empty()) {
				// Just past the `+` when there is one, clear of the input it runs into.
				const float tag = insertable
									  ? std::min(total * 0.5f + INSERT_RADIUS + VALUE_HEIGHT, total - 28.0f)
									  : total * 0.5f;
				valueAt.push_back(
					AlongWire(points, lengths, total > 0.0f ? std::max(tag, 0.0f) / total : 0.5f)
				);
			}
			DrawCommand base = NodeCanvasCommand(DrawKind::Rectangle, linkEntity, collector, spatial, open);
			for (const Vector2 &at : valueAt) {
				ValueTag(out, request, base, at, style->ValueText, tinted(link->LineColor), view.Zoom);
			}
			if (insertable) {
				// Halfway along the longest stretch between waypoints, so it never
				// sits on a waypoint or crowds a port; halfway along a wire without.
				std::vector<float> stops{0.0f};
				for (const Vector2 &waypoint : waypointsAt) {
					float nearest = std::numeric_limits<float>::max();
					float at = 0.0f;
					for (size_t index = 0; index < points.size(); index++) {
						const float gap = Length(points[index] - waypoint);
						if (gap < nearest) {
							nearest = gap;
							at = lengths[index];
						}
					}
					stops.push_back(at);
				}
				stops.push_back(total);
				std::sort(stops.begin(), stops.end());
				float middle = total * 0.5f;
				float longest = -1.0f;
				for (size_t index = 1; index < stops.size(); index++) {
					if (stops[index] - stops[index - 1] > longest) {
						longest = stops[index] - stops[index - 1];
						middle = (stops[index] + stops[index - 1]) * 0.5f;
					}
				}
				InsertButton(
					out, base, AlongWire(points, lengths, total > 0.0f ? middle / total : 0.5f), view.Zoom
				);
			}
		});
	}

	// --- overlays -----------------------------------------------------------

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
			DrawCommand box = NodeCanvasCommand(DrawKind::Rectangle, canvas, collector, spatial, open);
			box.Bounds = request.Drag.Box;
			box.Tint = SELECTED;
			box.Transparency = 0.94f;
			out.Commands.push_back(box);
			box.Kind = DrawKind::Outline;
			box.Thickness = pixel;
			box.Transparency = 0.5f;
			out.Commands.push_back(box);
		}
		if (request.Menu.Canvas == canvas) {
			EmitNodeCanvasMenu(store, request, collector, view.Zoom, out);
		}
		const NodeCanvasWire &wire = request.Wire;
		if (wire.Canvas != canvas) {
			return;
		}

		DrawCommand ring = NodeCanvasCommand(DrawKind::Outline, canvas, collector, spatial, open);
		ring.Thickness = HINT_WIDTH * pixel;
		ring.Tint = ACCEPTS;
		ring.Transparency = 0.35f;
		for (const Entity port : wire.Compatible) {
			if (const Resolved *where = store.Get<Resolved>(port); where != nullptr && where->Rendered) {
				ring.Bounds = NodeCanvasInflate(PaintBoundsOf(*where), 3.0f * pixel);
				ring.CornerRadius = ring.Bounds.Width() * 0.5f;
				out.Commands.push_back(ring);
			}
		}

		const Color3 colour = !wire.OverPort ? Color3{1.0f, 1.0f, 1.0f} : wire.Accepts ? ACCEPTS : REFUSES;
		if (const Resolved *target = store.Get<Resolved>(wire.Target); target != nullptr && wire.OverPort) {
			ring.Bounds = NodeCanvasInflate(PaintBoundsOf(*target), 3.0f * pixel);
			ring.CornerRadius = ring.Bounds.Width() * 0.5f;
			ring.Thickness = SELECTION_WIDTH * pixel;
			ring.Tint = colour;
			ring.Transparency = 0.0f;
			out.Commands.push_back(ring);
		}

		DrawCommand style = NodeCanvasCommand(DrawKind::Rectangle, canvas, collector, spatial, open);
		style.Tint = colour;
		PullCurve(out, style, wire.From, wire.To, PULL_WIDTH * pixel);

		if (wire.OverPort && !wire.Accepts && !wire.Reason.empty()) {
			const Vector2 pointer = wire.PulledFromOutput ? wire.To : wire.From;
			const Vector2 at = pointer + Vector2{14.0f, 10.0f} * pixel;
			NodeCanvasText(
				out,
				request,
				style,
				Rect{at, at + Vector2{320.0f, STATUS_TEXT_SIZE + 4.0f} * pixel},
				wire.Reason,
				REFUSES,
				STATUS_TEXT_SIZE * pixel,
				FontFace::Regular,
				TextXAlignment::Left,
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
		const Rect bounds = PaintBoundsOf(resolved);
		const Rect clip = resolved.Clip;
		const NodeCanvasNodeStatus *status = store.Get<NodeCanvasNodeStatus>(node);
		const NodeState state = status != nullptr ? status->State : NodeState::Idle;
		const NodeCanvasNode *policy = store.Get<NodeCanvasNode>(node);
		const Color3 accent = NodeCanvasAccentOf(store, node);
		const Color3 stateColour =
			state == NodeState::Running || state == NodeState::Succeeded ? accent : NodeStateColour(state);
		const float radius = NodeCanvasNodeRadius(store, node, resolved.AbsoluteSize);
		const bool rows = policy != nullptr && policy->InputLayout == InputPortLayout::Rows;

		// A disabled node is veiled so it reads as switched off.
		if (policy != nullptr && !policy->Enabled) {
			DrawCommand veil = NodeCanvasCommand(DrawKind::Rectangle, node, collector, spatial, clip);
			veil.Bounds = bounds;
			veil.CornerRadius = radius;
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
					DrawCommand route =
						NodeCanvasCommand(DrawKind::Rectangle, node, collector, spatial, clip);
					route.Tint = NodeStateColour(NodeState::Bypassed);
					NodeCanvasSegment(out, route, PaintCentre(*from), PaintCentre(*to), STATE_WIDTH * pixel);
				}
			} else {
				DrawCommand invalid = NodeCanvasCommand(DrawKind::Outline, node, collector, spatial, clip);
				invalid.Bounds = NodeCanvasInflate(bounds, 6.0f * pixel);
				invalid.CornerRadius = radius + 6.0f * pixel;
				invalid.Thickness = STATE_WIDTH * pixel;
				invalid.Tint = NodeStateColour(NodeState::Failed);
				out.Commands.push_back(invalid);
			}
		}

		// The state outline: a running node in its accent, a finished one in
		// a fainter accent, a warning or failure in its own colour.
		const bool isSelected = selected.contains(node);
		if (state != NodeState::Idle && !isSelected) {
			DrawCommand outline = NodeCanvasCommand(DrawKind::Outline, node, collector, spatial, clip);
			outline.Bounds = bounds;
			outline.CornerRadius = radius;
			outline.Thickness = STATE_WIDTH * pixel;
			outline.Tint = stateColour;
			outline.Transparency = state == NodeState::Succeeded ? 0.55f : 0.1f;
			out.Commands.push_back(outline);
		}

		if (isSelected) {
			DrawCommand outline = NodeCanvasCommand(DrawKind::Outline, node, collector, spatial, clip);
			outline.Bounds = bounds;
			outline.CornerRadius = radius;
			outline.Thickness = SELECTION_WIDTH * pixel;
			outline.Tint = accent;
			out.Commands.push_back(outline);

			if (policy != nullptr && policy->Resizable && !rows) {
				// An L in the bottom-right corner says the corner can be pulled.
				DrawCommand grip = NodeCanvasCommand(DrawKind::Rectangle, node, collector, spatial, clip);
				grip.Tint = SELECTED;
				grip.Transparency = 0.4f;
				const float arm = 8.0f * pixel;
				const float thick = 2.0f * pixel;
				const Vector2 corner = bounds.Max - Vector2{4.0f, 4.0f} - Vector2{radius, radius} * 0.3f;
				grip.Bounds = Rect{corner - Vector2{arm, thick}, corner};
				out.Commands.push_back(grip);
				grip.Bounds = Rect{corner - Vector2{thick, arm}, corner};
				out.Commands.push_back(grip);
			}
		}

		// A `Rows` node draws its progress and status inside, in their own rows.
		if (!rows && status != nullptr && status->Progress >= 0.0f && std::isfinite(status->Progress)) {
			const float amount = std::clamp(status->Progress, 0.0f, 1.0f);
			const float inset = std::max(radius * 0.6f, 2.0f);
			DrawCommand track = NodeCanvasCommand(DrawKind::Rectangle, node, collector, spatial, clip);
			track.Bounds = Rect{
				Vector2{bounds.Min.X + inset, bounds.Max.Y - PROGRESS_HEIGHT - 3.0f},
				Vector2{bounds.Max.X - inset, bounds.Max.Y - 3.0f},
			};
			track.CornerRadius = PROGRESS_HEIGHT * 0.5f;
			track.Tint = Color3{1.0f, 1.0f, 1.0f};
			track.Transparency = 0.91f;
			out.Commands.push_back(track);
			DrawCommand fill = track;
			fill.Bounds.Max.X = track.Bounds.Min.X + track.Bounds.Width() * amount;
			fill.Tint = state == NodeState::Idle ? accent : stateColour;
			fill.Transparency = 0.0f;
			if (fill.Bounds.Width() > 0.0f) {
				out.Commands.push_back(fill);
			}
		}

		if (!rows && status != nullptr && !status->Text.empty()) {
			DrawCommand text = NodeCanvasCommand(DrawKind::Text, node, collector, spatial, clip);
			const Vector2 at{bounds.Min.X + 2.0f, bounds.Max.Y + STATUS_GAP};
			NodeCanvasText(
				out,
				request,
				text,
				Rect{at, at + Vector2{std::max(bounds.Width(), 120.0f), STATUS_TEXT_SIZE + 4.0f}},
				status->Text,
				state == NodeState::Idle ? STATUS_IDLE : stateColour,
				STATUS_TEXT_SIZE,
				FontFace::Regular,
				TextXAlignment::Left,
				zoom
			);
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
		DrawCommand text = NodeCanvasCommand(DrawKind::Text, group, collector, spatial, resolved.Clip);
		const Vector2 at = resolved.AbsolutePosition + Vector2{10.0f, 4.0f};
		NodeCanvasText(
			out,
			request,
			text,
			Rect{at, at + Vector2{resolved.AbsoluteSize.X - 20.0f, GROUP_TEXT_SIZE + 6.0f}},
			state->Title,
			Color3{0.88f, 0.90f, 0.93f},
			GROUP_TEXT_SIZE,
			FontFace::Bold,
			TextXAlignment::Left,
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
			return Color3{0.96f, 0.72f, 0.24f};
		case NodeState::Failed:
			return Color3{0.95f, 0.33f, 0.35f};
		case NodeState::Bypassed:
			return Color3{0.55f, 0.55f, 0.55f};
		}
		return Color3{0.45f, 0.45f, 0.45f};
	}
}

#include "NodeCanvasChrome.hpp"

#include "ElementModifiers.hpp"
#include "NodeCanvasPaint.hpp"

#include <engine/gui/NodeCanvas.hpp>
#include <engine/gui/Services.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

namespace engine::gui {

	std::span<const std::string_view> NodeCanvasIconNames() {
		static constexpr std::array<std::string_view, 20> NAMES{
			"dot",	 "robot", "eye", "wave", "math",  "number", "text",	  "image", "gear",	 "play",
			"clock", "bolt",  "box", "code", "check", "filter", "branch", "globe", "layers", "flag",
		};
		return NAMES;
	}
}

namespace engine::gui::detail {

	namespace {
		using core::Color3;
		using core::Rect;
		using core::Vector2;
		using ecs::Entity;

		constexpr float CHROME_PI = 3.14159265f;

		// Node bands, in canvas pixels.
		constexpr float HEADER = 42.0f;
		constexpr float SIDE = 14.0f;
		constexpr float SUBTITLE_ROW = 22.0f;
		constexpr float PORT_ROW = 24.0f;
		constexpr float WIDGET_GAP = 4.0f;
		constexpr float PROGRESS_ROW = 14.0f;
		constexpr float FOOTER_ROW = 22.0f;
		constexpr float BOTTOM = 8.0f;
		constexpr float ICON_CHIP = 26.0f;

		// Type sizes.
		constexpr float TITLE_SIZE = 14.0f;
		constexpr float BODY_SIZE = 12.0f;
		constexpr float BADGE_SIZE = 10.0f;

		const Color3 INK{0.91f, 0.93f, 0.95f};
		const Color3 TRACK{1.0f, 1.0f, 1.0f};
		const Color3 KNOB{0.93f, 0.95f, 0.97f};
		const Color3 FAILED{0.95f, 0.33f, 0.35f};
		const Color3 WARNING{0.96f, 0.72f, 0.24f};
		const Color3 MUTED{0.55f, 0.57f, 0.60f};
		const Color3 NO_ACCENT{0.29f, 0.87f, 0.50f};

		Rect ChromeBounds(const Resolved &resolved) {
			return Rect{resolved.AbsolutePosition, resolved.AbsolutePosition + resolved.AbsoluteSize};
		}

		bool RowsOffsetOnly(const core::UDim2 &value) {
			return value.X.Scale == 0.0f && value.Y.Scale == 0.0f;
		}

		// A widget row's height: its kind's, or an image's own when it sets one.
		float RowHeightOf(const NodeCanvasWidget &widget) {
			if (widget.Kind == NodeWidgetKind::Image && widget.Value > 0.0) {
				return static_cast<float>(std::min(widget.Value, 1024.0));
			}
			return NodeCanvasWidgetHeight(widget.Kind);
		}

		// The colours a colour widget's palette offers.
		constexpr std::array<Color3, 12> SWATCHES{{
			{1.0f, 1.0f, 1.0f},
			{0.55f, 0.58f, 0.62f},
			{0.95f, 0.33f, 0.35f},
			{0.98f, 0.55f, 0.24f},
			{0.96f, 0.72f, 0.24f},
			{0.92f, 0.86f, 0.30f},
			{0.29f, 0.87f, 0.50f},
			{0.18f, 0.78f, 0.70f},
			{0.13f, 0.83f, 0.93f},
			{0.38f, 0.65f, 0.98f},
			{0.65f, 0.50f, 0.98f},
			{0.93f, 0.45f, 0.75f},
		}};

		bool Typed(NodeWidgetKind kind) {
			return kind == NodeWidgetKind::Number || kind == NodeWidgetKind::Text ||
				   kind == NodeWidgetKind::Color;
		}

		const NodeCanvasNodeStyle &StyleOf(const ecs::Store &store, Entity node) {
			static const NodeCanvasNodeStyle fallback;
			const NodeCanvasNodeStyle *style = store.Get<NodeCanvasNodeStyle>(node);
			return style != nullptr ? *style : fallback;
		}

		// A port lives on the bottom edge when it says so; otherwise on its
		// direction's side.
		bool OnBottom(const NodeCanvasPort &port) {
			return port.Edge == NodePortEdge::Bottom;
		}

		// Writes an element's place so its centre lands on `centre` at `size`,
		// whatever its anchor. False when nothing changed.
		bool PlaceCentred(ecs::Store &store, Entity entity, Vector2 centre, Vector2 size) {
			const Element *element = store.Get<Element>(entity);
			if (element == nullptr) {
				return false;
			}
			const Vector2 anchor = element->AnchorPoint;
			const core::UDim2 position{
				0.0f,
				centre.X - size.X * 0.5f + size.X * anchor.X,
				0.0f,
				centre.Y - size.Y * 0.5f + size.Y * anchor.Y,
			};
			const core::UDim2 sized{0.0f, size.X, 0.0f, size.Y};
			if (element->Position == position && element->Size == sized) {
				return false;
			}
			Element *mutable_ = store.GetMutable<Element>(entity);
			mutable_->Position = position;
			mutable_->Size = sized;
			return true;
		}

		std::string ColourText(const Color3 &colour) {
			const auto channel = [](float value) {
				return static_cast<int>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
			};
			char text[16];
			std::snprintf(
				text, sizeof(text), "#%02X%02X%02X", channel(colour.R), channel(colour.G), channel(colour.B)
			);
			return text;
		}

		std::string_view Trimmed(std::string_view text) {
			while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
				text.remove_prefix(1);
			}
			while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
				text.remove_suffix(1);
			}
			return text;
		}

		bool ReadNumber(std::string_view text, double &out) {
			const std::string owned(Trimmed(text));
			if (owned.empty()) {
				return false;
			}
			char *end = nullptr;
			const double value = std::strtod(owned.c_str(), &end);
			if (end == owned.c_str() || *end != '\0' || !std::isfinite(value)) {
				return false;
			}
			out = value;
			return true;
		}

		bool ReadColourText(std::string_view text, Color3 &out) {
			text = Trimmed(text);
			if (!text.empty() && text.front() == '#') {
				text.remove_prefix(1);
			}
			if (text.size() == 6) {
				unsigned value = 0;
				const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
				if (error != std::errc{} || end != text.data() + text.size()) {
					return false;
				}
				out = Color3{
					static_cast<float>((value >> 16) & 0xFF) / 255.0f,
					static_cast<float>((value >> 8) & 0xFF) / 255.0f,
					static_cast<float>(value & 0xFF) / 255.0f,
				};
				return true;
			}
			// "r, g, b" in 0 to 255.
			std::array<float, 3> parts{};
			size_t found = 0;
			while (!text.empty() && found < parts.size()) {
				const size_t comma = text.find(',');
				double value = 0.0;
				if (!ReadNumber(text.substr(0, comma), value)) {
					return false;
				}
				parts[found++] = static_cast<float>(std::clamp(value, 0.0, 255.0) / 255.0);
				text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
			}
			if (found != parts.size() || !text.empty()) {
				return false;
			}
			out = Color3{parts[0], parts[1], parts[2]};
			return true;
		}

		// --- icons -----------------------------------------------------------

		// One stroke of an icon in a unit box, a ring when `Ring` is set, or a
		// filled dot when `Dot` is.
		struct IconStroke {
			std::vector<Vector2> Points;
			bool Ring = false;
			Vector2 Centre{};
			float Radius = 0.0f;
			bool Dot = false;
		};

		IconStroke IconLine(std::initializer_list<Vector2> points) {
			return IconStroke{std::vector<Vector2>(points)};
		}

		IconStroke IconRing(Vector2 centre, float radius) {
			IconStroke stroke{{}};
			stroke.Ring = true;
			stroke.Centre = centre;
			stroke.Radius = radius;
			return stroke;
		}

		IconStroke IconSpot(Vector2 centre, float radius) {
			IconStroke stroke{{}};
			stroke.Dot = true;
			stroke.Centre = centre;
			stroke.Radius = radius;
			return stroke;
		}

		// The built-in icons, drawn in a 1 by 1 box.
		std::vector<IconStroke> IconStrokes(std::string_view name) {
			if (name == "dot") {
				return {IconSpot({0.5f, 0.5f}, 0.2f)};
			}
			if (name == "robot") {
				return {
					IconLine({{0.2f, 0.35f}, {0.8f, 0.35f}, {0.8f, 0.85f}, {0.2f, 0.85f}, {0.2f, 0.35f}}),
					IconLine({{0.5f, 0.35f}, {0.5f, 0.18f}}),
					IconSpot({0.5f, 0.14f}, 0.06f),
					IconSpot({0.37f, 0.58f}, 0.07f),
					IconSpot({0.63f, 0.58f}, 0.07f),
					IconLine({{0.38f, 0.73f}, {0.62f, 0.73f}}),
					IconLine({{0.08f, 0.55f}, {0.2f, 0.55f}}),
					IconLine({{0.8f, 0.55f}, {0.92f, 0.55f}}),
				};
			}
			if (name == "eye") {
				return {
					IconLine({{0.06f, 0.5f}, {0.28f, 0.28f}, {0.5f, 0.22f}, {0.72f, 0.28f}, {0.94f, 0.5f}}),
					IconLine({{0.06f, 0.5f}, {0.28f, 0.72f}, {0.5f, 0.78f}, {0.72f, 0.72f}, {0.94f, 0.5f}}),
					IconRing({0.5f, 0.5f}, 0.14f),
				};
			}
			if (name == "wave") {
				return {IconLine(
					{{0.05f, 0.5f},
					 {0.17f, 0.25f},
					 {0.3f, 0.5f},
					 {0.42f, 0.75f},
					 {0.55f, 0.5f},
					 {0.67f, 0.25f},
					 {0.8f, 0.5f},
					 {0.95f, 0.72f}}
				)};
			}
			if (name == "math") {
				return {
					IconLine({{0.78f, 0.15f}, {0.22f, 0.15f}, {0.55f, 0.5f}, {0.22f, 0.85f}, {0.78f, 0.85f}})
				};
			}
			if (name == "number") {
				return {
					IconLine({{0.38f, 0.12f}, {0.3f, 0.88f}}),
					IconLine({{0.7f, 0.12f}, {0.62f, 0.88f}}),
					IconLine({{0.15f, 0.36f}, {0.88f, 0.36f}}),
					IconLine({{0.12f, 0.64f}, {0.85f, 0.64f}}),
				};
			}
			if (name == "text") {
				return {IconLine({{0.18f, 0.18f}, {0.82f, 0.18f}}), IconLine({{0.5f, 0.18f}, {0.5f, 0.86f}})};
			}
			if (name == "image") {
				return {
					IconLine(
						{{0.12f, 0.18f}, {0.88f, 0.18f}, {0.88f, 0.82f}, {0.12f, 0.82f}, {0.12f, 0.18f}}
					),
					IconLine({{0.12f, 0.72f}, {0.38f, 0.45f}, {0.58f, 0.65f}, {0.7f, 0.54f}, {0.88f, 0.72f}}),
					IconSpot({0.66f, 0.36f}, 0.07f),
				};
			}
			if (name == "gear") {
				std::vector<IconStroke> strokes{IconRing({0.5f, 0.5f}, 0.24f), IconSpot({0.5f, 0.5f}, 0.07f)};
				static const std::array<std::array<Vector2, 2>, 6> spokes = [] {
					std::array<std::array<Vector2, 2>, 6> made{};
					for (size_t index = 0; index < made.size(); index++) {
						const float angle = static_cast<float>(index) * CHROME_PI / 3.0f;
						const Vector2 direction{std::cos(angle), std::sin(angle)};
						made[index] = {
							Vector2{0.5f, 0.5f} + direction * 0.3f, Vector2{0.5f, 0.5f} + direction * 0.44f
						};
					}
					return made;
				}();
				for (const auto &spoke : spokes) {
					strokes.push_back(IconLine({spoke[0], spoke[1]}));
				}
				return strokes;
			}
			if (name == "play") {
				return {IconLine({{0.28f, 0.16f}, {0.82f, 0.5f}, {0.28f, 0.84f}, {0.28f, 0.16f}})};
			}
			if (name == "clock") {
				return {
					IconRing({0.5f, 0.5f}, 0.38f), IconLine({{0.5f, 0.24f}, {0.5f, 0.5f}, {0.68f, 0.62f}})
				};
			}
			if (name == "bolt") {
				return {IconLine(
					{{0.6f, 0.08f},
					 {0.25f, 0.55f},
					 {0.5f, 0.55f},
					 {0.4f, 0.92f},
					 {0.75f, 0.42f},
					 {0.5f, 0.42f},
					 {0.6f, 0.08f}}
				)};
			}
			if (name == "box") {
				return {
					IconLine(
						{{0.5f, 0.1f},
						 {0.88f, 0.3f},
						 {0.88f, 0.72f},
						 {0.5f, 0.92f},
						 {0.12f, 0.72f},
						 {0.12f, 0.3f},
						 {0.5f, 0.1f}}
					),
					IconLine({{0.12f, 0.3f}, {0.5f, 0.5f}, {0.88f, 0.3f}}),
					IconLine({{0.5f, 0.5f}, {0.5f, 0.92f}}),
				};
			}
			if (name == "code") {
				return {
					IconLine({{0.32f, 0.25f}, {0.08f, 0.5f}, {0.32f, 0.75f}}),
					IconLine({{0.68f, 0.25f}, {0.92f, 0.5f}, {0.68f, 0.75f}}),
					IconLine({{0.58f, 0.15f}, {0.42f, 0.85f}}),
				};
			}
			if (name == "check") {
				return {IconLine({{0.15f, 0.52f}, {0.4f, 0.76f}, {0.86f, 0.26f}})};
			}
			if (name == "filter") {
				return {IconLine(
					{{0.1f, 0.18f},
					 {0.9f, 0.18f},
					 {0.58f, 0.55f},
					 {0.58f, 0.86f},
					 {0.42f, 0.78f},
					 {0.42f, 0.55f},
					 {0.1f, 0.18f}}
				)};
			}
			if (name == "branch") {
				return {
					IconRing({0.28f, 0.2f}, 0.1f),
					IconRing({0.28f, 0.8f}, 0.1f),
					IconRing({0.74f, 0.36f}, 0.1f),
					IconLine({{0.28f, 0.3f}, {0.28f, 0.7f}}),
					IconLine({{0.74f, 0.46f}, {0.74f, 0.52f}, {0.32f, 0.7f}}),
				};
			}
			if (name == "globe") {
				return {
					IconRing({0.5f, 0.5f}, 0.38f),
					IconLine({{0.12f, 0.5f}, {0.88f, 0.5f}}),
					IconLine({{0.5f, 0.12f}, {0.36f, 0.3f}, {0.32f, 0.5f}, {0.36f, 0.7f}, {0.5f, 0.88f}}),
					IconLine({{0.5f, 0.12f}, {0.64f, 0.3f}, {0.68f, 0.5f}, {0.64f, 0.7f}, {0.5f, 0.88f}}),
				};
			}
			if (name == "layers") {
				return {
					IconLine({{0.5f, 0.14f}, {0.9f, 0.34f}, {0.5f, 0.54f}, {0.1f, 0.34f}, {0.5f, 0.14f}}),
					IconLine({{0.1f, 0.52f}, {0.5f, 0.72f}, {0.9f, 0.52f}}),
					IconLine({{0.1f, 0.7f}, {0.5f, 0.9f}, {0.9f, 0.7f}}),
				};
			}
			if (name == "flag") {
				return {
					IconLine({{0.22f, 0.9f}, {0.22f, 0.1f}}),
					IconLine(
						{{0.22f, 0.14f}, {0.82f, 0.14f}, {0.68f, 0.33f}, {0.82f, 0.52f}, {0.22f, 0.52f}}
					),
				};
			}
			return {};
		}

		// The glyph at the right of the header that says what the work did.
		void
		StateGlyph(DrawList &out, DrawCommand style, NodeState state, Vector2 centre, const Color3 &accent) {
			const float thick = 1.6f;
			switch (state) {
			case NodeState::Idle:
				return;
			case NodeState::Running:
				style.Tint = accent;
				NodeCanvasArc(out, style, centre, 6.0f, -CHROME_PI * 0.5f, CHROME_PI * 1.4f, thick);
				return;
			case NodeState::Succeeded: {
				style.Tint = accent;
				const std::array<Vector2, 3> tick{
					centre + Vector2{-5.5f, 0.0f},
					centre + Vector2{-1.5f, 4.0f},
					centre + Vector2{6.0f, -4.5f}
				};
				NodeCanvasPolyline(out, style, tick, thick);
				return;
			}
			case NodeState::Warning:
				style.Tint = WARNING;
				NodeCanvasSegment(
					out, style, centre + Vector2{0.0f, -6.0f}, centre + Vector2{0.0f, 1.5f}, thick + 0.4f
				);
				NodeCanvasSegment(
					out, style, centre + Vector2{0.0f, 4.5f}, centre + Vector2{0.0f, 5.5f}, thick + 0.6f
				);
				return;
			case NodeState::Failed:
				style.Tint = FAILED;
				NodeCanvasSegment(
					out, style, centre + Vector2{-5.0f, -5.0f}, centre + Vector2{5.0f, 5.0f}, thick
				);
				NodeCanvasSegment(
					out, style, centre + Vector2{-5.0f, 5.0f}, centre + Vector2{5.0f, -5.0f}, thick
				);
				return;
			case NodeState::Bypassed: {
				style.Tint = MUTED;
				NodeCanvasSegment(
					out, style, centre + Vector2{-6.0f, 0.0f}, centre + Vector2{6.0f, 0.0f}, thick
				);
				const std::array<Vector2, 3> head{
					centre + Vector2{2.0f, -3.5f}, centre + Vector2{6.0f, 0.0f}, centre + Vector2{2.0f, 3.5f}
				};
				NodeCanvasPolyline(out, style, head, thick);
				return;
			}
			}
		}

		// --- widgets ---------------------------------------------------------

		// The widget a node row holds, synced each layout: its label shows its
		// value, its field is editable only for the typed kinds, and an edit is
		// taken into the value once its field lets go of the keyboard.
		void SyncWidget(ecs::Store &store, Entity entity, Entity focused) {
			const NodeCanvasWidget *widget = store.Get<NodeCanvasWidget>(entity);
			const Label *label = store.Get<Label>(entity);
			const Entry *entry = store.Get<Entry>(entity);
			if (widget == nullptr || label == nullptr || entry == nullptr) {
				return;
			}
			const bool typed = Typed(widget->Kind);
			if (entry->TextEditable != typed || entry->ClearTextOnFocus) {
				Entry *field = store.GetMutable<Entry>(entity);
				field->TextEditable = typed;
				field->ClearTextOnFocus = false;
			}
			if (typed && entity == focused) {
				if (!widget->Editing) {
					store.GetMutable<NodeCanvasWidget>(entity)->Editing = true;
				}
				return;
			}
			if (widget->Editing) {
				NodeCanvasWidget *editing = store.GetMutable<NodeCanvasWidget>(entity);
				editing->Editing = false;
				(void)CommitNodeCanvasWidgetText(*editing, label->Text);
				widget = editing;
			}
			const std::string shown = FormatNodeCanvasWidget(*widget);
			const TextYAlignment vertical =
				widget->Kind == NodeWidgetKind::Slider ? TextYAlignment::Top : TextYAlignment::Center;
			const TextXAlignment horizontal =
				widget->Kind == NodeWidgetKind::Slider || widget->Kind == NodeWidgetKind::Number
					? TextXAlignment::Right
					: TextXAlignment::Left;
			if (label->Text != shown || label->YAlignment != vertical || label->XAlignment != horizontal) {
				Label *text = store.GetMutableImmediate<Label>(entity);
				text->Text = shown;
				text->YAlignment = vertical;
				text->XAlignment = horizontal;
			}
		}

		// Lays out one `Rows` node: its height from its bands, its side ports
		// down the rows, its bottom ports along the bottom edge and each widget
		// in a row of its own.
		void ArrangeNode(ecs::Store &store, Entity node) {
			const Element *element = store.Get<Element>(node);
			const NodeCanvasNode *state = store.Get<NodeCanvasNode>(node);
			if (element == nullptr || state == nullptr || !RowsOffsetOnly(element->Size)) {
				return;
			}
			const float width = element->Size.X.Offset;
			const NodeRows rows = MeasureNodeRows(store, node, Vector2{width, element->Size.Y.Offset});
			const float height = std::max(rows.Height, state->MinimumSize.Y);
			if (element->Size.Y.Offset != height) {
				store.GetMutable<Element>(node)->Size.Y.Offset = height;
			}
			const bool collapsed = StyleOf(store, node).Collapsed;
			const float headerCentre = rows.Header > 0.0f ? rows.Header * 0.5f : 16.0f;

			std::vector<Entity> left;
			std::vector<Entity> right;
			std::vector<Entity> bottom;
			std::vector<Entity> widgets;
			store.EachChild(node, [&](Entity child) {
				if (const NodeCanvasPort *port = store.Get<NodeCanvasPort>(child)) {
					if (OnBottom(*port)) {
						bottom.push_back(child);
					} else if (port->Direction == NodePortDirection::Input) {
						left.push_back(child);
					} else {
						right.push_back(child);
					}
				} else if (store.Get<NodeCanvasWidget>(child) != nullptr) {
					widgets.push_back(child);
				}
			});

			const auto sizeOf = [&](Entity entity) {
				const Element *placed = store.Get<Element>(entity);
				if (placed == nullptr || !RowsOffsetOnly(placed->Size)) {
					return Vector2{10.0f, 10.0f};
				}
				return Vector2{placed->Size.X.Offset, placed->Size.Y.Offset};
			};
			const auto side = [&](const std::vector<Entity> &ports, float x) {
				for (size_t index = 0; index < ports.size(); index++) {
					const float y = collapsed ? headerCentre
											  : rows.PortsTop + (static_cast<float>(index) + 0.5f) * PORT_ROW;
					PlaceCentred(store, ports[index], Vector2{x, y}, sizeOf(ports[index]));
				}
			};
			side(left, 0.0f);
			side(right, width);
			for (size_t index = 0; index < bottom.size(); index++) {
				const float x =
					width * (static_cast<float>(index) + 1.0f) / (static_cast<float>(bottom.size()) + 1.0f);
				PlaceCentred(store, bottom[index], Vector2{x, height}, sizeOf(bottom[index]));
			}
			float y = rows.WidgetsTop;
			for (const Entity widget : widgets) {
				const float rowHeight = RowHeightOf(*store.Get<NodeCanvasWidget>(widget));
				const Vector2 size{std::max(width - SIDE * 2.0f, 1.0f), rowHeight};
				PlaceCentred(store, widget, Vector2{SIDE + size.X * 0.5f, y + rowHeight * 0.5f}, size);
				y += rowHeight + WIDGET_GAP;
			}
		}

		std::string FooterText(const ecs::Store &store, Entity node) {
			return StyleOf(store, node).Footer;
		}
	}

	// --- layout -------------------------------------------------------------

	float NodeCanvasWidgetHeight(NodeWidgetKind kind) {
		return kind == NodeWidgetKind::Slider  ? 36.0f
			   : kind == NodeWidgetKind::Step  ? 20.0f
			   : kind == NodeWidgetKind::Image ? 120.0f
											   : 26.0f;
	}

	NodeRows MeasureNodeRows(const ecs::Store &store, Entity node, Vector2 size) {
		const NodeCanvasNodeStyle &style = StyleOf(store, node);
		const NodeCanvasNode *state = store.Get<NodeCanvasNode>(node);
		const NodeCanvasNodeStatus *status = store.Get<NodeCanvasNodeStatus>(node);
		const bool rows = state != nullptr && state->InputLayout == InputPortLayout::Rows;

		NodeRows measured;
		measured.Header = style.ShowHeader ? HEADER : 0.0f;
		float y = measured.Header;
		if (style.Collapsed) {
			measured.PortsTop = 0.0f;
			measured.WidgetsTop = y;
			measured.Height = rows ? std::max(measured.Header, 32.0f) : size.Y;
			return measured;
		}

		if (!style.Subtitle.empty()) {
			measured.SubtitleCentre = y + SUBTITLE_ROW * 0.5f;
			y += SUBTITLE_ROW;
		} else {
			y += measured.Header > 0.0f ? 2.0f : 8.0f;
		}

		size_t inputs = 0;
		size_t outputs = 0;
		float widgets = 0.0f;
		store.EachChild(node, [&](Entity child) {
			if (const NodeCanvasPort *port = store.Get<NodeCanvasPort>(child)) {
				if (!OnBottom(*port)) {
					(port->Direction == NodePortDirection::Input ? inputs : outputs)++;
				}
			} else if (const NodeCanvasWidget *widget = store.Get<NodeCanvasWidget>(child)) {
				widgets += RowHeightOf(*widget) + WIDGET_GAP;
			}
		});
		measured.PortsTop = y;
		measured.PortRows = std::max(inputs, outputs);
		y += static_cast<float>(measured.PortRows) * PORT_ROW;
		measured.WidgetsTop = y + (widgets > 0.0f ? WIDGET_GAP : 0.0f);
		y = measured.WidgetsTop + widgets;

		const bool progress =
			status != nullptr && status->Progress >= 0.0f && std::isfinite(status->Progress);
		const bool footer = !style.Footer.empty() || (status != nullptr && !status->Text.empty());
		if (rows) {
			if (progress) {
				measured.ProgressCentre = y + PROGRESS_ROW * 0.5f;
				y += PROGRESS_ROW;
			}
			if (footer) {
				measured.FooterCentre = y + FOOTER_ROW * 0.5f;
				y += FOOTER_ROW;
			}
			measured.Height = y + BOTTOM;
			return measured;
		}

		// Anything else keeps its authored height, and its footer sits on the
		// bottom edge. Its progress and status line are the overlay's.
		measured.Height = size.Y;
		if (!style.Footer.empty()) {
			measured.FooterCentre = size.Y - BOTTOM - FOOTER_ROW * 0.5f;
		}
		return measured;
	}

	void ArrangeNodeCanvases(ecs::Store &store) {
		std::vector<Entity> widgets;
		store.Each<NodeCanvasWidget>([&](Entity entity, const NodeCanvasWidget &) {
			widgets.push_back(entity);
		});
		if (!widgets.empty()) {
			const Entity focused = FocusedTextBox(store);
			for (const Entity widget : widgets) {
				SyncWidget(store, widget, focused);
			}
		}
		std::vector<Entity> nodes;
		store.Each<NodeCanvasNode>([&](Entity entity, const NodeCanvasNode &node) {
			if (node.InputLayout == InputPortLayout::Rows) {
				nodes.push_back(entity);
			}
		});
		for (const Entity node : nodes) {
			ArrangeNode(store, node);
		}
	}

	float NodeCanvasNodeRadius(const ecs::Store &store, Entity node, Vector2 size) {
		if (const ElementModifiers *own = store.Get<ElementModifiers>(node);
			own != nullptr && own->Corners != CornerMode::None) {
			return OwnCornerRadius(*own, size, 1.0f);
		}
		float radius = -1.0f;
		store.EachChild(node, [&](Entity child) {
			if (const Corner *corner = store.Get<Corner>(child)) {
				radius = corner->Radius.Resolve(std::min(size.X, size.Y));
			}
		});
		if (radius >= 0.0f) {
			return radius;
		}
		return std::clamp(StyleOf(store, node).CornerRadius, 0.0f, std::min(size.X, size.Y) * 0.5f);
	}

	Color3 NodeCanvasAccentOf(const ecs::Store &store, Entity node) {
		const NodeCanvasNodeStyle *style = store.Get<NodeCanvasNodeStyle>(node);
		return style != nullptr ? style->Accent : NO_ACCENT;
	}

	// --- node chrome --------------------------------------------------------

	void EmitNodeCanvasNodeBackdrop(
		const ecs::Store &store,
		const std::unordered_set<Entity> &selected,
		Entity node,
		Entity collector,
		const Resolved &resolved,
		float zoom,
		DrawList &out
	) {
		const bool spatial = store.Get<SpatialCanvas>(collector) != nullptr;
		const Rect bounds = ChromeBounds(resolved);
		const float radius = NodeCanvasNodeRadius(store, node, resolved.AbsoluteSize);
		const Background *body = store.Get<Background>(node);
		if (body != nullptr && body->Transparency >= 1.0f) {
			return;
		}
		DrawCommand layer = NodeCanvasCommand(DrawKind::Rectangle, node, collector, spatial, resolved.Clip);
		layer.Tint = Color3{0.0f, 0.0f, 0.0f};
		// A soft drop shadow: three widening layers, lower than the node.
		if (zoom >= 0.35f) {
			constexpr std::array<std::pair<float, float>, 3> SHADOW{
				{{1.0f, 0.78f}, {3.5f, 0.87f}, {7.0f, 0.94f}}
			};
			for (const auto &[spread, clear] : SHADOW) {
				layer.Bounds = NodeCanvasInflate(bounds, spread);
				layer.Bounds.Min.Y += 4.0f;
				layer.Bounds.Max.Y += 4.0f;
				layer.CornerRadius = radius + spread;
				layer.Transparency = clear;
				out.Commands.push_back(layer);
			}
		}
		// A selected or running node glows in its accent.
		const NodeCanvasNodeStatus *status = store.Get<NodeCanvasNodeStatus>(node);
		const bool running = status != nullptr && status->State == NodeState::Running;
		if (selected.contains(node) || running) {
			const Color3 accent = NodeCanvasAccentOf(store, node);
			const float strength = selected.contains(node) ? 1.0f : 0.7f;
			constexpr std::array<std::pair<float, float>, 3> GLOW{
				{{2.0f, 0.72f}, {5.0f, 0.86f}, {9.0f, 0.94f}}
			};
			layer.Tint = accent;
			for (const auto &[spread, clear] : GLOW) {
				layer.Bounds = NodeCanvasInflate(bounds, spread);
				layer.CornerRadius = radius + spread;
				layer.Transparency = 1.0f - (1.0f - clear) * strength;
				out.Commands.push_back(layer);
			}
		}
	}

	void EmitNodeCanvasNodeChrome(
		const ecs::Store &store,
		const CompileRequest &request,
		Entity node,
		Entity collector,
		const Resolved &resolved,
		float zoom,
		DrawList &out
	) {
		const bool spatial = store.Get<SpatialCanvas>(collector) != nullptr;
		const NodeCanvasNodeStyle &style = StyleOf(store, node);
		const NodeCanvasNode *state = store.Get<NodeCanvasNode>(node);
		const NodeCanvasNodeStatus *status = store.Get<NodeCanvasNodeStatus>(node);
		const NodeState work = status != nullptr ? status->State : NodeState::Idle;
		const Rect bounds = ChromeBounds(resolved);
		const Rect clip = resolved.Clip.Intersection(NodeCanvasInflate(bounds, 1.0f));
		const float width = bounds.Width();
		const NodeRows rows = MeasureNodeRows(store, node, resolved.AbsoluteSize);
		const Color3 accent = style.Accent;
		DrawCommand base = NodeCanvasCommand(DrawKind::Rectangle, node, collector, spatial, clip);

		if (rows.Header > 0.0f) {
			const float centre = bounds.Min.Y + rows.Header * 0.5f;
			float left = bounds.Min.X + 12.0f;
			float right = bounds.Max.X - 12.0f;

			if (!style.Icon.empty()) {
				const Rect chip{
					Vector2{left, centre - ICON_CHIP * 0.5f},
					Vector2{left + ICON_CHIP, centre + ICON_CHIP * 0.5f}
				};
				DrawCommand fill = base;
				fill.Bounds = chip;
				fill.CornerRadius = 8.0f;
				fill.Tint = accent;
				fill.Transparency = 0.86f;
				out.Commands.push_back(fill);
				fill.Kind = DrawKind::Outline;
				fill.Thickness = 1.0f;
				fill.Transparency = 0.78f;
				out.Commands.push_back(fill);
				DrawCommand stroke = base;
				stroke.Tint = accent;
				const Rect glyph = NodeCanvasInflate(chip, -6.5f);
				if (!EmitNodeCanvasIcon(out, stroke, style.Icon, glyph, 1.5f)) {
					DrawCommand image = base;
					image.Kind = DrawKind::Image;
					image.Bounds = NodeCanvasInflate(chip, -3.0f);
					image.Image = core::Name(style.Icon);
					image.Scale = ScaleType::Fit;
					image.Tint = Color3{1.0f, 1.0f, 1.0f};
					out.Commands.push_back(image);
				}
				left = chip.Max.X + 10.0f;
			}

			if (work != NodeState::Idle) {
				StateGlyph(out, base, work, Vector2{right - 6.0f, centre}, accent);
				right -= 22.0f;
			}

			if (!style.Badge.empty()) {
				const float badgeWidth = std::min(
					NodeCanvasTextWidth(request, style.Badge, BADGE_SIZE, FontFace::Code) + 12.0f,
					width * 0.4f
				);
				const Rect pill{Vector2{right - badgeWidth, centre - 8.5f}, Vector2{right, centre + 8.5f}};
				DrawCommand fill = base;
				fill.Bounds = pill;
				fill.CornerRadius = 6.0f;
				fill.Tint = accent;
				fill.Transparency = 0.87f;
				out.Commands.push_back(fill);
				NodeCanvasText(
					out,
					request,
					base,
					pill,
					style.Badge,
					accent,
					BADGE_SIZE,
					FontFace::Code,
					TextXAlignment::Center,
					zoom
				);
				right = pill.Min.X - 8.0f;
			}

			std::string_view title = state != nullptr ? std::string_view(state->Title) : std::string_view{};
			if (title.empty() && state != nullptr && state->Id.IsValid()) {
				title = state->Id.Text();
			}
			NodeCanvasText(
				out,
				request,
				base,
				Rect{Vector2{left, centre - 10.0f}, Vector2{right, centre + 10.0f}},
				title,
				style.TitleColor,
				TITLE_SIZE,
				FontFace::Bold,
				TextXAlignment::Left,
				zoom
			);
		}

		if (rows.SubtitleCentre >= 0.0f) {
			const float centre = bounds.Min.Y + rows.SubtitleCentre;
			NodeCanvasText(
				out,
				request,
				base,
				Rect{
					Vector2{bounds.Min.X + SIDE, centre - 10.0f}, Vector2{bounds.Max.X - SIDE, centre + 10.0f}
				},
				style.Subtitle,
				INK,
				BODY_SIZE,
				FontFace::Code,
				TextXAlignment::Left,
				zoom,
				0.12f
			);
		}

		if (rows.ProgressCentre >= 0.0f && status != nullptr) {
			const float centre = bounds.Min.Y + rows.ProgressCentre;
			DrawCommand track = base;
			track.Bounds = Rect{
				Vector2{bounds.Min.X + SIDE, centre - 2.0f}, Vector2{bounds.Max.X - SIDE, centre + 2.0f}
			};
			track.CornerRadius = 2.0f;
			track.Tint = TRACK;
			track.Transparency = 0.91f;
			out.Commands.push_back(track);
			const float amount = std::clamp(status->Progress, 0.0f, 1.0f);
			if (amount > 0.0f) {
				DrawCommand fill = track;
				fill.Bounds.Max.X = track.Bounds.Min.X + std::max(track.Bounds.Width() * amount, 4.0f);
				fill.Tint = work == NodeState::Failed	 ? FAILED
							: work == NodeState::Warning ? WARNING
														 : accent;
				fill.Transparency = 0.0f;
				out.Commands.push_back(fill);
			}
		}

		if (rows.FooterCentre >= 0.0f) {
			const float centre = bounds.Min.Y + rows.FooterCentre;
			float left = bounds.Min.X + SIDE;
			const float right = bounds.Max.X - SIDE;
			const std::string footer = FooterText(store, node);
			if (!footer.empty()) {
				NodeCanvasText(
					out,
					request,
					base,
					Rect{Vector2{left, centre - 10.0f}, Vector2{right, centre + 10.0f}},
					footer,
					INK,
					BODY_SIZE,
					FontFace::Regular,
					TextXAlignment::Left,
					zoom,
					0.6f
				);
				left += NodeCanvasTextWidth(request, footer, BODY_SIZE, FontFace::Regular);
			}
			const bool rowsLayout = state != nullptr && state->InputLayout == InputPortLayout::Rows;
			if (rowsLayout && status != nullptr && !status->Text.empty() && left < right) {
				std::string line = footer.empty() ? status->Text : "  ·  " + status->Text;
				const Color3 colour = work == NodeState::Failed	   ? FAILED
									  : work == NodeState::Warning ? WARNING
									  : work == NodeState::Idle	   ? INK
																   : accent;
				NodeCanvasText(
					out,
					request,
					base,
					Rect{Vector2{left, centre - 10.0f}, Vector2{right, centre + 10.0f}},
					line,
					colour,
					BODY_SIZE,
					FontFace::Regular,
					TextXAlignment::Left,
					zoom,
					work == NodeState::Idle ? 0.6f : 0.1f
				);
			}
		}
	}

	// --- ports --------------------------------------------------------------

	void EmitNodeCanvasPortChrome(
		const ecs::Store &store,
		const CompileRequest &request,
		const std::unordered_set<Entity> &linked,
		Entity port,
		Entity collector,
		const Resolved &resolved,
		float zoom,
		DrawList &out
	) {
		const NodeCanvasPort *state = store.Get<NodeCanvasPort>(port);
		const Entity node = store.ParentOf(port);
		const Resolved *owner = store.Get<Resolved>(node);
		if (state == nullptr || owner == nullptr) {
			return;
		}
		const bool spatial = store.Get<SpatialCanvas>(collector) != nullptr;
		const NodeCanvasPortStyle *style = store.Get<NodeCanvasPortStyle>(port);
		const NodePortShape shape = style != nullptr ? style->Shape : NodePortShape::Circle;
		const Rect bounds = ChromeBounds(resolved);
		const Vector2 centre = bounds.Center();
		const float half = std::min(bounds.Width(), bounds.Height()) * 0.5f;
		const Background *bodyFill = store.Get<Background>(node);
		const Color3 body = bodyFill != nullptr ? bodyFill->Color : Color3{0.075f, 0.078f, 0.090f};
		const float pixel = 1.0f / std::max(zoom, 0.01f);
		const auto rounding = [&](float size) {
			return shape == NodePortShape::Circle ? size : shape == NodePortShape::Square ? 2.0f : 1.5f;
		};
		DrawCommand ring = NodeCanvasCommand(DrawKind::Outline, port, collector, spatial, resolved.Clip);
		ring.Rotation = shape == NodePortShape::Diamond ? 45.0f : 0.0f;
		const float diamond = shape == NodePortShape::Diamond ? 0.78f : 1.0f;

		// A ring in the node's colour cuts the dot out of the border it sits on.
		ring.Bounds = NodeCanvasInflate(
			Rect{centre - Vector2{half, half} * diamond, centre + Vector2{half, half} * diamond}, 1.5f
		);
		ring.CornerRadius = rounding(half * diamond + 1.5f);
		ring.Thickness = 2.0f;
		ring.Tint = body;
		out.Commands.push_back(ring);

		// No wire reaches it: hollow.
		if (!linked.contains(port) && half > 3.0f) {
			DrawCommand hole = ring;
			hole.Kind = DrawKind::Rectangle;
			const float inner = (half - 2.5f) * diamond;
			hole.Bounds = Rect{centre - Vector2{inner, inner}, centre + Vector2{inner, inner}};
			hole.CornerRadius = rounding(inner);
			out.Commands.push_back(hole);
		}

		if (request.Hovered == port && request.Wire.Canvas == ecs::NULL_ENTITY) {
			DrawCommand hover = ring;
			hover.Bounds = NodeCanvasInflate(
				Rect{centre - Vector2{half, half}, centre + Vector2{half, half}}, 3.0f * pixel
			);
			hover.CornerRadius = rounding(half + 3.0f * pixel);
			hover.Thickness = 1.5f * pixel;
			hover.Tint = Color3{1.0f, 1.0f, 1.0f};
			out.Commands.push_back(hover);
		}

		if (style != nullptr && !style->ShowLabel) {
			return;
		}
		const std::string_view label =
			style != nullptr && !style->Label.empty() ? std::string_view(style->Label) : state->Id.Text();
		const NodeCanvasNodeStyle &nodeStyle = StyleOf(store, node);
		if (label.empty() || nodeStyle.Collapsed) {
			return;
		}
		const Rect nodeBounds = ChromeBounds(*owner);
		const float middle = nodeBounds.Center().X;
		const bool onLeft = std::abs(centre.X - nodeBounds.Min.X) <= half + 1.0f;
		const bool onRight = std::abs(centre.X - nodeBounds.Max.X) <= half + 1.0f;
		if (!onLeft && !onRight) {
			return;
		}
		DrawCommand text =
			NodeCanvasCommand(DrawKind::Text, port, collector, spatial, owner->Clip.Intersection(nodeBounds));
		const Rect box =
			onLeft
				? Rect{Vector2{centre.X + half + 8.0f, centre.Y - 10.0f}, Vector2{middle - 2.0f, centre.Y + 10.0f}}
				: Rect{
					  Vector2{middle + 2.0f, centre.Y - 10.0f},
					  Vector2{centre.X - half - 8.0f, centre.Y + 10.0f}
				  };
		NodeCanvasText(
			out,
			request,
			text,
			box,
			label,
			INK,
			BODY_SIZE,
			FontFace::Regular,
			onLeft ? TextXAlignment::Left : TextXAlignment::Right,
			zoom,
			0.38f
		);
	}

	// --- widgets ------------------------------------------------------------

	Rect NodeCanvasSliderTrack(const Rect &bounds) {
		return Rect{
			Vector2{bounds.Min.X + 2.0f, bounds.Max.Y - 10.0f},
			Vector2{bounds.Max.X - 2.0f, bounds.Max.Y - 6.0f}
		};
	}

	namespace {
		// The box a typed or chosen value sits in: the right part of the row.
		Rect ValueBox(const Rect &bounds) {
			return Rect{
				Vector2{bounds.Min.X + bounds.Width() * 0.42f, bounds.Min.Y + 2.0f},
				Vector2{bounds.Max.X, bounds.Max.Y - 2.0f}
			};
		}
	}

	Rect NodeCanvasMenuRow(const ecs::Store &store, Entity widget, size_t index) {
		constexpr float ROW = 22.0f;
		const NodeCanvasWidget *state = store.Get<NodeCanvasWidget>(widget);
		const Resolved *where = store.Get<Resolved>(widget);
		if (state == nullptr || where == nullptr) {
			return Rect{};
		}
		const Rect bounds = ChromeBounds(*where);
		const Rect box = ValueBox(bounds);
		const bool palette = state->Kind == NodeWidgetKind::Color;
		constexpr float CELL = 22.0f;
		constexpr size_t COLUMNS = 6;
		const float rows =
			palette ? static_cast<float>((SWATCHES.size() + COLUMNS - 1) / COLUMNS) * (CELL + 4.0f) + 4.0f
					: static_cast<float>(NodeCanvasWidgetOptions(*state).size()) * ROW;
		// Below the widget, unless that runs past the bottom of what the canvas
		// shows and above fits better: then above it.
		float start = bounds.Max.Y + 2.0f;
		Entity canvas = store.ParentOf(widget);
		while (canvas != ecs::NULL_ENTITY && store.Get<NodeCanvas>(canvas) == nullptr) {
			canvas = store.ParentOf(canvas);
		}
		const NodeCanvas *view = store.Get<NodeCanvas>(canvas);
		const Resolved *frame = store.Get<Resolved>(canvas);
		if (view != nullptr && frame != nullptr && view->Zoom > 0.0f) {
			// The layout-space rectangle the canvas shows.
			const float top = frame->AbsolutePosition.Y + view->Pan.Y;
			const float bottom = top + frame->AbsoluteSize.Y / view->Zoom;
			const float above = bounds.Min.Y - 2.0f - rows;
			if (start + rows > bottom && above >= top) {
				start = above;
			} else if (start + rows > bottom && bottom - rows - top > 0.0f) {
				start = std::max(top, bottom - rows);
			}
		}
		if (palette) {
			const float left = box.Min.X + 4.0f;
			const Vector2 at{
				left + static_cast<float>(index % COLUMNS) * (CELL + 4.0f),
				start + 4.0f + static_cast<float>(index / COLUMNS) * (CELL + 4.0f)
			};
			return Rect{at, at + Vector2{CELL, CELL}};
		}
		const float top = start + static_cast<float>(index) * ROW;
		return Rect{Vector2{box.Min.X, top}, Vector2{box.Max.X, top + ROW}};
	}

	size_t NodeCanvasMenuCount(const NodeCanvasWidget &widget) {
		return widget.Kind == NodeWidgetKind::Color ? SWATCHES.size()
													: NodeCanvasWidgetOptions(widget).size();
	}

	Color3 NodeCanvasSwatch(size_t index) {
		return SWATCHES[index % SWATCHES.size()];
	}

	Rect NodeCanvasSwatchRect(const Rect &widgetBounds) {
		const Rect box = ValueBox(widgetBounds);
		const float centre = box.Center().Y;
		return Rect{Vector2{box.Min.X + 6.0f, centre - 7.0f}, Vector2{box.Min.X + 20.0f, centre + 7.0f}};
	}

	void EmitNodeCanvasMenu(
		const ecs::Store &store, const CompileRequest &request, Entity collector, float zoom, DrawList &out
	) {
		const NodeCanvasWidget *widget = store.Get<NodeCanvasWidget>(request.Menu.Widget);
		const Resolved *where = store.Get<Resolved>(request.Menu.Widget);
		if (widget == nullptr || where == nullptr || !where->Rendered) {
			return;
		}
		const auto options = NodeCanvasWidgetOptions(*widget);
		const size_t count = NodeCanvasMenuCount(*widget);
		if (count == 0) {
			return;
		}
		const bool spatial = store.Get<SpatialCanvas>(collector) != nullptr;
		Rect panel = NodeCanvasMenuRow(store, request.Menu.Widget, 0);
		for (size_t index = 1; index < count; index++) {
			const Rect row = NodeCanvasMenuRow(store, request.Menu.Widget, index);
			panel.Min = Vector2{std::min(panel.Min.X, row.Min.X), std::min(panel.Min.Y, row.Min.Y)};
			panel.Max = Vector2{std::max(panel.Max.X, row.Max.X), std::max(panel.Max.Y, row.Max.Y)};
		}
		panel = Rect{panel.Min - Vector2{4.0f, 4.0f}, panel.Max + Vector2{4.0f, 4.0f}};
		// Unclipped by the node: a menu hangs off whatever it opened from.
		constexpr float REACH = 1.0e6f;
		const Rect open{panel.Center() - Vector2{REACH, REACH}, panel.Center() + Vector2{REACH, REACH}};
		DrawCommand base =
			NodeCanvasCommand(DrawKind::Rectangle, request.Menu.Widget, collector, spatial, open);
		DrawCommand layer = base;
		layer.Bounds = NodeCanvasInflate(panel, 3.0f);
		layer.Bounds.Min.Y += 3.0f;
		layer.Bounds.Max.Y += 3.0f;
		layer.CornerRadius = 10.0f;
		layer.Tint = Color3{0.0f, 0.0f, 0.0f};
		layer.Transparency = 0.6f;
		out.Commands.push_back(layer);
		layer.Bounds = panel;
		layer.CornerRadius = 8.0f;
		layer.Tint = Color3{0.09f, 0.095f, 0.11f};
		layer.Transparency = 0.0f;
		out.Commands.push_back(layer);
		layer.Kind = DrawKind::Outline;
		layer.Thickness = 1.0f;
		layer.Tint = TRACK;
		layer.Transparency = 0.86f;
		out.Commands.push_back(layer);
		const Color3 accent = NodeCanvasAccentOf(store, store.ParentOf(request.Menu.Widget));
		// A colour's palette: one swatch a cell, the current one ringed.
		if (widget->Kind == NodeWidgetKind::Color) {
			for (size_t index = 0; index < count; index++) {
				const Rect cell = NodeCanvasMenuRow(store, request.Menu.Widget, index);
				DrawCommand swatch = base;
				swatch.Bounds = cell;
				swatch.CornerRadius = 5.0f;
				swatch.Tint = SWATCHES[index];
				out.Commands.push_back(swatch);
				const bool current = SWATCHES[index] == widget->Color;
				if (current || static_cast<int32_t>(index) == request.Menu.Hovered) {
					swatch.Kind = DrawKind::Outline;
					swatch.Bounds = NodeCanvasInflate(cell, 2.0f);
					swatch.CornerRadius = 7.0f;
					swatch.Thickness = 1.5f;
					swatch.Tint = current ? Color3{1.0f, 1.0f, 1.0f} : accent;
					out.Commands.push_back(swatch);
				}
			}
			return;
		}
		const std::string chosen = FormatNodeCanvasWidget(*widget);
		for (size_t index = 0; index < options.size(); index++) {
			const Rect row = NodeCanvasMenuRow(store, request.Menu.Widget, index);
			if (static_cast<int32_t>(index) == request.Menu.Hovered) {
				DrawCommand hover = base;
				hover.Bounds = Rect{row.Min + Vector2{3.0f, 1.0f}, row.Max - Vector2{3.0f, 1.0f}};
				hover.CornerRadius = 5.0f;
				hover.Tint = accent;
				hover.Transparency = 0.8f;
				out.Commands.push_back(hover);
			}
			const bool selected = options[index] == chosen;
			NodeCanvasText(
				out,
				request,
				base,
				Rect{row.Min + Vector2{10.0f, 0.0f}, row.Max - Vector2{22.0f, 0.0f}},
				options[index],
				selected ? accent : INK,
				BODY_SIZE,
				FontFace::Regular,
				TextXAlignment::Left,
				zoom
			);
			if (selected) {
				DrawCommand tick = base;
				tick.Tint = accent;
				const Vector2 centre{row.Max.X - 12.0f, row.Center().Y};
				const std::array<Vector2, 3> points{
					centre + Vector2{-4.0f, 0.0f},
					centre + Vector2{-1.0f, 3.0f},
					centre + Vector2{4.5f, -3.5f}
				};
				NodeCanvasPolyline(out, tick, points, 1.4f);
			}
		}
	}

	Rect NodeCanvasWidgetValueRect(const NodeCanvasWidget &widget, const Rect &bounds) {
		switch (widget.Kind) {
		case NodeWidgetKind::Slider:
			return Rect{
				Vector2{bounds.Min.X + bounds.Width() * 0.5f, bounds.Min.Y},
				Vector2{bounds.Max.X, bounds.Min.Y + 18.0f}
			};
		case NodeWidgetKind::Toggle:
		case NodeWidgetKind::Step:
		case NodeWidgetKind::Image:
			return Rect{};
		case NodeWidgetKind::Number:
		case NodeWidgetKind::Text: {
			const Rect box = ValueBox(bounds);
			return Rect{box.Min + Vector2{8.0f, 0.0f}, box.Max - Vector2{8.0f, 0.0f}};
		}
		case NodeWidgetKind::Color: {
			const Rect box = ValueBox(bounds);
			return Rect{box.Min + Vector2{26.0f, 0.0f}, box.Max - Vector2{8.0f, 0.0f}};
		}
		case NodeWidgetKind::Dropdown: {
			const Rect box = ValueBox(bounds);
			return Rect{box.Min + Vector2{8.0f, 0.0f}, box.Max - Vector2{22.0f, 0.0f}};
		}
		}
		return bounds;
	}

	void EmitNodeCanvasWidgetChrome(
		const ecs::Store &store,
		const CompileRequest &request,
		Entity entity,
		Entity collector,
		const Resolved &resolved,
		float zoom,
		DrawList &out
	) {
		const NodeCanvasWidget *widget = store.Get<NodeCanvasWidget>(entity);
		if (widget == nullptr) {
			return;
		}
		const bool spatial = store.Get<SpatialCanvas>(collector) != nullptr;
		const Rect bounds = ChromeBounds(resolved);
		const Color3 accent = NodeCanvasAccentOf(store, store.ParentOf(entity));
		const bool editing = widget->Editing || FocusedTextBox(store) == entity;
		DrawCommand base = NodeCanvasCommand(DrawKind::Rectangle, entity, collector, spatial, resolved.Clip);

		// An image row: the picture, rounded, with its badge in the corner.
		if (widget->Kind == NodeWidgetKind::Image) {
			DrawCommand frame = base;
			frame.Bounds = bounds;
			frame.CornerRadius = 8.0f;
			frame.Tint = Color3{0.04f, 0.047f, 0.063f};
			out.Commands.push_back(frame);
			if (!widget->Text.empty()) {
				DrawCommand image = base;
				image.Kind = DrawKind::Image;
				image.Bounds = bounds;
				image.CornerRadius = 8.0f;
				image.Image = core::Name(widget->Text);
				image.Scale = ScaleType::Crop;
				out.Commands.push_back(image);
			}
			frame.Kind = DrawKind::Outline;
			frame.Thickness = 1.0f;
			frame.Tint = TRACK;
			frame.Transparency = 0.9f;
			out.Commands.push_back(frame);
			if (!widget->Caption.empty()) {
				const float width =
					NodeCanvasTextWidth(request, widget->Caption, BADGE_SIZE, FontFace::Code) + 10.0f;
				const Rect pill{bounds.Max - Vector2{width + 6.0f, 21.0f}, bounds.Max - Vector2{6.0f, 6.0f}};
				DrawCommand tag = base;
				tag.Bounds = pill;
				tag.CornerRadius = 5.0f;
				tag.Tint = Color3{0.03f, 0.035f, 0.043f};
				tag.Transparency = 0.28f;
				out.Commands.push_back(tag);
				NodeCanvasText(
					out,
					request,
					base,
					pill,
					widget->Caption,
					INK,
					BADGE_SIZE,
					FontFace::Code,
					TextXAlignment::Center,
					zoom,
					0.25f
				);
			}
			return;
		}

		// A step row: its state dot, its label and its note, nothing to edit.
		if (widget->Kind == NodeWidgetKind::Step) {
			const int state = static_cast<int>(std::lround(widget->Value));
			const float centre = bounds.Center().Y;
			DrawCommand dot = base;
			const float radius = 3.2f;
			dot.Bounds = Rect{
				Vector2{bounds.Min.X + 4.0f - radius, centre - radius},
				Vector2{bounds.Min.X + 4.0f + radius, centre + radius}
			};
			dot.CornerRadius = radius;
			dot.Tint = state == 3 ? FAILED : state == 0 ? INK : accent;
			dot.Transparency = state == 0 ? 0.7f : 0.0f;
			out.Commands.push_back(dot);
			if (state == 1) {
				DrawCommand ring = base;
				ring.Tint = accent;
				NodeCanvasArc(
					out,
					ring,
					Vector2{bounds.Min.X + 4.0f, centre},
					radius + 2.5f,
					-CHROME_PI * 0.5f,
					CHROME_PI * 1.4f,
					1.2f
				);
			}
			NodeCanvasText(
				out,
				request,
				base,
				Rect{
					Vector2{bounds.Min.X + 16.0f, bounds.Min.Y},
					Vector2{bounds.Max.X - bounds.Width() * 0.3f, bounds.Max.Y}
				},
				widget->Caption,
				INK,
				BODY_SIZE,
				FontFace::Regular,
				TextXAlignment::Left,
				zoom,
				state == 0 ? 0.58f : 0.22f
			);
			NodeCanvasText(
				out,
				request,
				base,
				Rect{Vector2{bounds.Max.X - bounds.Width() * 0.3f, bounds.Min.Y}, bounds.Max},
				widget->Text,
				INK,
				BADGE_SIZE + 0.5f,
				FontFace::Code,
				TextXAlignment::Right,
				zoom,
				0.66f
			);
			return;
		}

		// The caption: the top row of a slider, the left of anything else.
		const Rect caption =
			widget->Kind == NodeWidgetKind::Slider
				? Rect{bounds.Min, Vector2{bounds.Min.X + bounds.Width() * 0.6f, bounds.Min.Y + 18.0f}}
				: Rect{bounds.Min, Vector2{bounds.Min.X + bounds.Width() * 0.4f, bounds.Max.Y}};
		NodeCanvasText(
			out,
			request,
			base,
			caption,
			widget->Caption,
			INK,
			BODY_SIZE,
			FontFace::Regular,
			TextXAlignment::Left,
			zoom,
			0.38f
		);

		switch (widget->Kind) {
		case NodeWidgetKind::Slider: {
			const Rect track = NodeCanvasSliderTrack(bounds);
			DrawCommand bar = base;
			bar.Bounds = track;
			bar.CornerRadius = 2.0f;
			bar.Tint = TRACK;
			bar.Transparency = 0.9f;
			out.Commands.push_back(bar);
			const double span = widget->Maximum - widget->Minimum;
			const float amount =
				span > 0.0
					? static_cast<float>(std::clamp((widget->Value - widget->Minimum) / span, 0.0, 1.0))
					: 0.0f;
			const float x = track.Min.X + track.Width() * amount;
			if (amount > 0.0f) {
				bar.Bounds.Max.X = x;
				bar.Tint = accent;
				bar.Transparency = 0.0f;
				out.Commands.push_back(bar);
			}
			const Vector2 knob{x, track.Center().Y};
			DrawCommand dot = base;
			dot.Bounds = Rect{knob - Vector2{6.0f, 6.0f}, knob + Vector2{6.0f, 6.0f}};
			dot.CornerRadius = 6.0f;
			dot.Tint = KNOB;
			out.Commands.push_back(dot);
			dot.Kind = DrawKind::Outline;
			dot.Thickness = 1.5f;
			dot.Tint = accent;
			out.Commands.push_back(dot);
			break;
		}
		case NodeWidgetKind::Toggle: {
			const float centre = bounds.Center().Y;
			const Rect track{
				Vector2{bounds.Max.X - 30.0f, centre - 8.0f}, Vector2{bounds.Max.X, centre + 8.0f}
			};
			DrawCommand fill = base;
			fill.Bounds = track;
			fill.CornerRadius = 8.0f;
			fill.Tint = widget->Checked ? accent : TRACK;
			fill.Transparency = widget->Checked ? 0.0f : 0.86f;
			out.Commands.push_back(fill);
			const Vector2 knob{widget->Checked ? track.Max.X - 8.0f : track.Min.X + 8.0f, centre};
			fill.Bounds = Rect{knob - Vector2{6.0f, 6.0f}, knob + Vector2{6.0f, 6.0f}};
			fill.CornerRadius = 6.0f;
			fill.Tint = KNOB;
			fill.Transparency = 0.0f;
			out.Commands.push_back(fill);
			break;
		}
		case NodeWidgetKind::Number:
		case NodeWidgetKind::Text:
		case NodeWidgetKind::Color:
		case NodeWidgetKind::Dropdown: {
			const Rect box = ValueBox(bounds);
			DrawCommand fill = base;
			fill.Bounds = box;
			fill.CornerRadius = 6.0f;
			fill.Tint = TRACK;
			fill.Transparency = 0.95f;
			out.Commands.push_back(fill);
			fill.Kind = DrawKind::Outline;
			fill.Thickness = editing ? 1.5f : 1.0f;
			fill.Tint = editing ? accent : TRACK;
			fill.Transparency = editing ? 0.0f : 0.9f;
			out.Commands.push_back(fill);
			if (widget->Kind == NodeWidgetKind::Color) {
				const float centre = box.Center().Y;
				DrawCommand swatch = base;
				swatch.Bounds =
					Rect{Vector2{box.Min.X + 6.0f, centre - 7.0f}, Vector2{box.Min.X + 20.0f, centre + 7.0f}};
				swatch.CornerRadius = 4.0f;
				swatch.Tint = widget->Color;
				out.Commands.push_back(swatch);
				swatch.Kind = DrawKind::Outline;
				swatch.Thickness = 1.0f;
				swatch.Tint = TRACK;
				swatch.Transparency = 0.8f;
				out.Commands.push_back(swatch);
			}
			if (widget->Kind == NodeWidgetKind::Dropdown) {
				const Vector2 tip{box.Max.X - 11.0f, box.Center().Y + 2.0f};
				DrawCommand chevron = base;
				chevron.Tint = INK;
				chevron.Transparency = 0.35f;
				const std::array<Vector2, 3> points{
					tip + Vector2{-4.0f, -4.0f}, tip, tip + Vector2{4.0f, -4.0f}
				};
				NodeCanvasPolyline(out, chevron, points, 1.4f);
			}
			break;
		}
		case NodeWidgetKind::Step:
		case NodeWidgetKind::Image:
			break;
		}
	}

	std::string FormatNodeCanvasWidget(const NodeCanvasWidget &widget) {
		switch (widget.Kind) {
		case NodeWidgetKind::Slider:
		case NodeWidgetKind::Number: {
			char text[64];
			std::snprintf(text, sizeof(text), "%.*f", std::clamp(widget.Precision, 0, 6), widget.Value);
			return text;
		}
		case NodeWidgetKind::Toggle:
			return {};
		case NodeWidgetKind::Dropdown: {
			if (!widget.Text.empty()) {
				return widget.Text;
			}
			const auto options = NodeCanvasWidgetOptions(widget);
			return options.empty() ? std::string{} : std::string(options.front());
		}
		case NodeWidgetKind::Text:
			return widget.Text;
		case NodeWidgetKind::Color:
			return ColourText(widget.Color);
		case NodeWidgetKind::Step:
		case NodeWidgetKind::Image:
			return {};
		}
		return {};
	}

	double FitNodeCanvasWidgetValue(const NodeCanvasWidget &widget, double value) {
		if (!std::isfinite(value)) {
			return widget.Value;
		}
		if (widget.Step > 0.0) {
			value = widget.Minimum + std::round((value - widget.Minimum) / widget.Step) * widget.Step;
		}
		if (widget.Maximum > widget.Minimum) {
			value = std::clamp(value, widget.Minimum, widget.Maximum);
		}
		return value;
	}

	bool CommitNodeCanvasWidgetText(NodeCanvasWidget &widget, std::string_view text) {
		switch (widget.Kind) {
		case NodeWidgetKind::Slider:
		case NodeWidgetKind::Number: {
			double value = 0.0;
			if (!ReadNumber(text, value)) {
				return false;
			}
			widget.Value = FitNodeCanvasWidgetValue(widget, value);
			return true;
		}
		case NodeWidgetKind::Text:
			widget.Text = std::string(text);
			return true;
		case NodeWidgetKind::Color:
			return ReadColourText(text, widget.Color);
		case NodeWidgetKind::Dropdown:
			for (const std::string_view option : NodeCanvasWidgetOptions(widget)) {
				if (option == Trimmed(text)) {
					widget.Text = std::string(option);
					return true;
				}
			}
			return false;
		case NodeWidgetKind::Toggle:
		case NodeWidgetKind::Step:
		case NodeWidgetKind::Image:
			return false;
		}
		return false;
	}

	std::vector<std::string_view> NodeCanvasWidgetOptions(const NodeCanvasWidget &widget) {
		std::vector<std::string_view> options;
		std::string_view rest = widget.Options;
		while (!rest.empty()) {
			const size_t end = rest.find('\n');
			const std::string_view option = Trimmed(rest.substr(0, end));
			if (!option.empty()) {
				options.push_back(option);
			}
			rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
		}
		return options;
	}

	bool EmitNodeCanvasIcon(
		DrawList &out, const DrawCommand &style, std::string_view name, const Rect &box, float thickness
	) {
		const std::vector<IconStroke> strokes = IconStrokes(name);
		if (strokes.empty()) {
			return false;
		}
		const float side = std::min(box.Width(), box.Height());
		const Vector2 origin = box.Center() - Vector2{side, side} * 0.5f;
		const auto place = [&](Vector2 unit) { return origin + unit * side; };
		std::vector<Vector2> points;
		for (const IconStroke &stroke : strokes) {
			if (stroke.Dot) {
				DrawCommand dot = style;
				dot.Kind = DrawKind::Rectangle;
				const Vector2 centre = place(stroke.Centre);
				const float radius = std::max(stroke.Radius * side, thickness * 0.6f);
				dot.Bounds = Rect{centre - Vector2{radius, radius}, centre + Vector2{radius, radius}};
				dot.CornerRadius = radius;
				dot.Rotation = 0.0f;
				out.Commands.push_back(dot);
				continue;
			}
			if (stroke.Ring) {
				NodeCanvasArc(
					out, style, place(stroke.Centre), stroke.Radius * side, 0.0f, CHROME_PI * 2.0f, thickness
				);
				continue;
			}
			points.clear();
			for (const Vector2 &point : stroke.Points) {
				points.push_back(place(point));
			}
			NodeCanvasPolyline(out, style, points, thickness);
		}
		return true;
	}
}

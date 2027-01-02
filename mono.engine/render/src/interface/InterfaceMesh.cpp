#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/interface/InterfaceMesh.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>

namespace engine::render {

	InterfaceScissor
	ScissorFor(const core::Rect &clip, const core::Vector2 &canvas, const core::Vector2 &targetPixels) {
		const float scaleX = targetPixels.X > 0.0f && canvas.X > 0.0f ? targetPixels.X / canvas.X : 1.0f;
		const float scaleY = targetPixels.Y > 0.0f && canvas.Y > 0.0f ? targetPixels.Y / canvas.Y : 1.0f;

		const float left = std::max(0.0f, std::floor(clip.Min.X * scaleX));
		const float top = std::max(0.0f, std::floor(clip.Min.Y * scaleY));
		const float right = std::max(left, std::ceil(clip.Max.X * scaleX));
		const float bottom = std::max(top, std::ceil(clip.Max.Y * scaleY));

		InterfaceScissor scissor;
		scissor.X = static_cast<int32_t>(left);
		scissor.Y = static_cast<int32_t>(top);
		scissor.Width = static_cast<int32_t>(right - left);
		scissor.Height = static_cast<int32_t>(bottom - top);
		return scissor;
	}

	namespace {
		// The most vertices one interface mesh holds. Indices are 32-bit: a
		// 16-bit index silently dropped every primitive past 65,535 vertices,
		// which a large node canvas reached. This ceiling only refuses a mesh
		// no interface could mean to build.
		constexpr size_t MAXIMUM_INTERFACE_VERTICES = size_t{1} << 26;
		using core::Rect;
		using core::Vector2;

		constexpr float PI = 3.14159265358979323846f;

		// How far past a softened edge its triangles reach, in canvas pixels. A
		// whole one leaves the fade its room on a surface seen at half size.
		constexpr float EDGE_FRINGE = 1.0f;

		uint32_t Packed(const core::Color3 &tint, float transparency) {
			const auto channel = [](float value) {
				return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
			};
			const uint8_t alpha = channel(1.0f - transparency);
			return static_cast<uint32_t>(channel(tint.R)) | (static_cast<uint32_t>(channel(tint.G)) << 8) |
				   (static_cast<uint32_t>(channel(tint.B)) << 16) | (static_cast<uint32_t>(alpha) << 24);
		}

		uint32_t Packed(const gui::DrawCommand &command) {
			return Packed(command.Tint, command.Transparency);
		}

		bool SameClip(const Rect &left, const Rect &right) {
			return left.Min.X == right.Min.X && left.Min.Y == right.Min.Y && left.Max.X == right.Max.X &&
				   left.Max.Y == right.Max.Y;
		}

		void SetClip(InterfaceVertex &vertex, const Rect &clip) {
			vertex.ClipMinX = clip.Min.X;
			vertex.ClipMinY = clip.Min.Y;
			vertex.ClipMaxX = clip.Max.X;
			vertex.ClipMaxY = clip.Max.Y;
		}

		bool SameMasks(const InterfaceBatch &left, const InterfaceBatch &right) {
			if (left.MaskCount != right.MaskCount) return false;
			for (size_t index = 0; index < left.MaskCount; index++) {
				const InterfaceMask &a = left.Masks[index];
				const InterfaceMask &b = right.Masks[index];
				if (!SameClip(a.Bounds, b.Bounds) || a.CornerRadius != b.CornerRadius) return false;
			}
			return true;
		}

		Typeface FaceFor(gui::FontFace face) {
			switch (face) {
			case gui::FontFace::Code:
				return Typeface::Monospace;
			case gui::FontFace::Bold:
				return Typeface::Display;
			case gui::FontFace::Regular:
			case gui::FontFace::Italic:
				return Typeface::Interface;
			}
			return Typeface::Interface;
		}

		float WidthOf(const GlyphAtlas &atlas, Typeface face, std::string_view text, float scale) {
			return atlas.Measure(face, text) * scale;
		}

		// --- rich text --------------------------------------------------------
		//
		// **The whole feature is "look up the style at a byte offset".** A
		// `gui::DrawSpan` is a range over the command's own string, so measuring
		// and drawing both walk the run character by character and ask which
		// span covers the one in hand. That is what lets one pass lay out mixed
		// faces and sizes with the *renderer's* metrics, which is the property
		// `gui/RichText.hpp` was arranged around.

		const gui::DrawSpan *SpanAt(const gui::DrawCommand &command, size_t offset) {
			// Linear, because a marked-up run has a handful of spans and a
			// binary search over three entries is slower than looking at them.
			for (const gui::DrawSpan &span : command.Spans) {
				if (offset >= span.Begin && offset < span.End) {
					return &span;
				}
			}
			return nullptr;
		}

		// How one character is drawn, after any span covering it.
		struct RunStyle {
			Typeface Face = Typeface::Interface;
			float Scale = 1.0f;
			uint32_t Colour = 0xFFFFFFFFu;
			bool Underline = false;
			bool Strike = false;
		};

		RunStyle StyleAt(
			const gui::DrawCommand &command,
			size_t offset,
			const RunStyle &base,
			float atlasPixels,
			bool colouring
		) {
			const gui::DrawSpan *span = SpanAt(command, offset);
			if (span == nullptr) {
				return base;
			}

			RunStyle style = base;
			style.Face = FaceFor(span->Font);
			if (span->Size > 0 && atlasPixels > 0.0f) {
				style.Scale = static_cast<float>(span->Size) / atlasPixels;
			}

			// **The stroke pass keeps the stroke's colour whatever the span
			// says.** A span's colour is the colour of the letter, and an
			// outline drawn in it would be an outline nobody could see.
			if (colouring) {
				style.Colour = Packed(span->Tint, span->Transparency);
			}
			style.Underline = span->Underline;
			style.Strike = span->Strike;
			return style;
		}

		// The width of one byte range, with each character's own face and size.
		float WidthOfRange(
			const GlyphAtlas &atlas,
			const gui::DrawCommand &command,
			size_t begin,
			size_t end,
			const RunStyle &base,
			float atlasPixels
		) {
			// The overwhelmingly common case is a run with no spans at all, and
			// `GlyphAtlas::Measure` is what that path has always used.
			if (command.Spans.empty()) {
				return WidthOf(
					atlas, base.Face, std::string_view(command.Text).substr(begin, end - begin), base.Scale
				);
			}

			float width = 0.0f;
			for (size_t at = begin; at < end; at++) {
				const RunStyle style = StyleAt(command, at, base, atlasPixels, false);
				const auto codepoint = static_cast<char32_t>(static_cast<unsigned char>(command.Text[at]));
				if (const Glyph *glyph = atlas.Find(style.Face, codepoint)) {
					width += glyph->Advance * style.Scale;
				}
			}
			return width;
		}

		// One drawn line, as a range over the command's own string.
		//
		// **Ranges and not copies, and that is what rich text needed.** A span
		// is a byte offset into `DrawCommand::Text`, so a line held as a
		// substring has lost the one thing the style lookup asks for. It also
		// stops the wrap allocating a string per line per frame, which it did.
		struct Line {
			size_t Begin = 0;
			size_t End = 0;

			// Whether an ellipsis is drawn after the range. The dots are not in
			// the string, so they carry the run's own style rather than that of
			// whatever span happened to end there.
			bool Ellipsis = false;
		};

		std::vector<Line> LinesOf(
			const gui::DrawCommand &command, const GlyphAtlas &atlas, const RunStyle &base, float atlasPixels
		) {
			std::vector<Line> lines;
			const float available = std::max(command.Bounds.Width(), 0.0f);

			size_t paragraphStart = 0;
			while (paragraphStart <= command.Text.size()) {
				const size_t newline = command.Text.find('\n', paragraphStart);
				const size_t paragraphEnd = newline == std::string::npos ? command.Text.size() : newline;

				if (!command.Wrapped || available <= 0.0f || paragraphStart == paragraphEnd) {
					lines.push_back(Line{paragraphStart, paragraphEnd, false});
				} else {
					size_t first = paragraphStart;
					while (first < paragraphEnd) {
						while (first < paragraphEnd && command.Text[first] == ' ') {
							first++;
						}
						if (first >= paragraphEnd) {
							break;
						}

						size_t fit = first;
						size_t word = std::string::npos;
						for (size_t end = first + 1; end <= paragraphEnd; end++) {
							if (command.Text[end - 1] == ' ') {
								word = end - 1;
							}
							if (WidthOfRange(atlas, command, first, end, base, atlasPixels) > available) {
								break;
							}
							fit = end;
						}

						if (fit == first) {
							fit = first + 1;
						} else if (fit < paragraphEnd && word != std::string::npos && word > first) {
							fit = word;
						}

						lines.push_back(Line{first, fit, false});
						first = fit;
					}
				}

				if (newline == std::string::npos) {
					break;
				}
				paragraphStart = newline + 1;
			}

			if (lines.empty()) {
				lines.push_back(Line{});
			}

			if (!command.Wrapped && command.Truncate == gui::TextTruncate::AtEnd && available > 0.0f) {
				constexpr std::string_view dots = "...";
				const float dotsWidth = WidthOf(atlas, base.Face, dots, base.Scale);

				for (Line &line : lines) {
					if (WidthOfRange(atlas, command, line.Begin, line.End, base, atlasPixels) <= available) {
						continue;
					}

					line.Ellipsis = true;
					while (line.End > line.Begin &&
						   WidthOfRange(atlas, command, line.Begin, line.End, base, atlasPixels) + dotsWidth >
							   available) {
						line.End--;
					}
				}
			}

			return lines;
		}
	}

	InterfaceMesh::Rotation InterfaceMesh::TurnOf(const gui::DrawCommand &command) {
		Rotation turn;
		turn.Pivot = core::Vector2{
			(command.Bounds.Min.X + command.Bounds.Max.X) * 0.5f,
			(command.Bounds.Min.Y + command.Bounds.Max.Y) * 0.5f,
		};

		if (command.Rotation == 0.0f) {
			return turn;
		}

		const float angle = command.Rotation * PI / 180.0f;
		turn.Sine = std::sin(angle);
		turn.Cosine = std::cos(angle);
		return turn;
	}

	uint32_t InterfaceMesh::Shade(uint32_t colour, const Vector2 &point) const {
		if (Ramp == nullptr) {
			return colour;
		}

		const float span = Ramp->Axis.X * Ramp->Axis.X + Ramp->Axis.Y * Ramp->Axis.Y;

		// A ramp with no length is one flat colour rather than a division by
		// zero, and the flat colour is the one at the start - which is what a
		// zero-width element ends up with and is invisible anyway.
		const float where = span > 0.0f ? std::clamp(
											  ((point.X - Ramp->Origin.X) * Ramp->Axis.X +
											   (point.Y - Ramp->Origin.Y) * Ramp->Axis.Y) /
												  span,
											  0.0f,
											  1.0f
										  )
										: 0.0f;

		const core::Color3 tint = Ramp->Color.Evaluate(where);
		const float fade = Ramp->Transparency.Evaluate(where);

		// **Multiplied into the colour and added to the transparency**, which is
		// Roblox's composition and is what makes a white ramp a no-op: a
		// gradient is a modifier on what the element already draws rather than a
		// second fill drawn over it.
		const float red = static_cast<float>(colour & 0xFFu) * std::clamp(tint.R, 0.0f, 1.0f);
		const float green = static_cast<float>((colour >> 8) & 0xFFu) * std::clamp(tint.G, 0.0f, 1.0f);
		const float blue = static_cast<float>((colour >> 16) & 0xFFu) * std::clamp(tint.B, 0.0f, 1.0f);
		const float alpha = static_cast<float>((colour >> 24) & 0xFFu) * std::clamp(1.0f - fade, 0.0f, 1.0f);

		const auto byte = [](float value) {
			return static_cast<uint32_t>(std::clamp(value + 0.5f, 0.0f, 255.0f));
		};
		return byte(red) | (byte(green) << 8) | (byte(blue) << 16) | (byte(alpha) << 24);
	}

	void InterfaceMesh::PushVertex(
		const gui::ShapeVertex &vertex,
		const Rect &bounds,
		const Rect &uv,
		uint32_t colour,
		const Rotation &turn
	) {
		const Vector2 &point = vertex.Point;
		float x = point.X;
		float y = point.Y;
		if (turn.Sine != 0.0f || turn.Cosine != 1.0f) {
			const float localX = x - turn.Pivot.X;
			const float localY = y - turn.Pivot.Y;
			x = turn.Pivot.X + localX * turn.Cosine - localY * turn.Sine;
			y = turn.Pivot.Y + localX * turn.Sine + localY * turn.Cosine;
		}

		// Held to the rectangle, because a softened edge reaches past it and an
		// atlas entry has a neighbour there.
		const float across =
			bounds.Width() > 0.0f ? std::clamp((point.X - bounds.Min.X) / bounds.Width(), 0.0f, 1.0f) : 0.0f;
		const float down = bounds.Height() > 0.0f
							   ? std::clamp((point.Y - bounds.Min.Y) / bounds.Height(), 0.0f, 1.0f)
							   : 0.0f;

		const uint32_t shaded = Shade(colour, point);

		InterfaceVertex made;
		made.X = x;
		made.Y = y;
		made.U = uv.Min.X + uv.Width() * across;
		made.V = uv.Min.Y + uv.Height() * down;
		made.R = static_cast<uint8_t>(shaded & 0xFFu);
		made.G = static_cast<uint8_t>((shaded >> 8) & 0xFFu);
		made.B = static_cast<uint8_t>((shaded >> 16) & 0xFFu);
		made.A = static_cast<uint8_t>((shaded >> 24) & 0xFFu);
		made.Inside = vertex.Inside;
		SetClip(made, VertexClip);
		VertexData.push_back(made);
	}

	void InterfaceMesh::PushShaded(
		std::span<const gui::ShapeVertex> polygon,
		const Rect &bounds,
		const Rect &uv,
		uint32_t colour,
		const Rotation &turn
	) {
		if (Ramp == nullptr) return;
		Pieces.Clear();
		gui::SplitAtGradient(polygon, *Ramp, Pieces);
		if (VertexData.size() + Pieces.Vertices.size() > MAXIMUM_INTERFACE_VERTICES) return;

		const auto base = static_cast<uint32_t>(VertexData.size());
		for (const gui::ShapeVertex &vertex : Pieces.Vertices) {
			PushVertex(vertex, bounds, uv, colour, turn);
		}
		for (const uint32_t index : Pieces.Indices) {
			IndexData.push_back(base + index);
		}
	}

	void InterfaceMesh::Push(const Rect &bounds, const Rect &uv, uint32_t colour, const Rotation &turn) {
		if (Ramp != nullptr) {
			const std::array<gui::ShapeVertex, 4> corners{
				gui::ShapeVertex{{bounds.Min.X, bounds.Min.Y}},
				gui::ShapeVertex{{bounds.Max.X, bounds.Min.Y}},
				gui::ShapeVertex{{bounds.Max.X, bounds.Max.Y}},
				gui::ShapeVertex{{bounds.Min.X, bounds.Max.Y}},
			};
			PushShaded(corners, bounds, uv, colour, turn);
			return;
		}

		if (VertexData.size() + 4 > MAXIMUM_INTERFACE_VERTICES) {
			return;
		}

		const auto base = static_cast<uint32_t>(VertexData.size());
		const auto vertex = [&](float x, float y, float u, float v) {
			if (turn.Sine != 0.0f || turn.Cosine != 1.0f) {
				const float localX = x - turn.Pivot.X;
				const float localY = y - turn.Pivot.Y;
				x = turn.Pivot.X + localX * turn.Cosine - localY * turn.Sine;
				y = turn.Pivot.Y + localX * turn.Sine + localY * turn.Cosine;
			}

			InterfaceVertex made;
			made.X = x;
			made.Y = y;
			made.U = u;
			made.V = v;
			made.R = static_cast<uint8_t>(colour & 0xFFu);
			made.G = static_cast<uint8_t>((colour >> 8) & 0xFFu);
			made.B = static_cast<uint8_t>((colour >> 16) & 0xFFu);
			made.A = static_cast<uint8_t>((colour >> 24) & 0xFFu);
			SetClip(made, VertexClip);
			VertexData.push_back(made);
		};

		vertex(bounds.Min.X, bounds.Min.Y, uv.Min.X, uv.Min.Y);
		vertex(bounds.Max.X, bounds.Min.Y, uv.Max.X, uv.Min.Y);
		vertex(bounds.Max.X, bounds.Max.Y, uv.Max.X, uv.Max.Y);
		vertex(bounds.Min.X, bounds.Max.Y, uv.Min.X, uv.Max.Y);

		IndexData.insert(IndexData.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
	}

	void InterfaceMesh::PushMarks(const gui::DrawCommand &command, const Vector2 &white, uint32_t colour) {
		const gui::MarkCount count = gui::MarksOf(command);
		const size_t marks = size_t{count.Columns} * count.Rows;
		const size_t firstVertex = VertexData.size();
		const size_t firstIndex = IndexData.size();
		if (marks == 0 || firstVertex + marks * 4 > MAXIMUM_INTERFACE_VERTICES) return;

		// Sized once and written in place: there are thousands, made again on each rebuild.
		InterfaceVertex corner;
		corner.U = white.X;
		corner.V = white.Y;
		corner.R = static_cast<uint8_t>(colour & 0xFFu);
		corner.G = static_cast<uint8_t>((colour >> 8) & 0xFFu);
		corner.B = static_cast<uint8_t>((colour >> 16) & 0xFFu);
		corner.A = static_cast<uint8_t>((colour >> 24) & 0xFFu);
		SetClip(corner, VertexClip);
		VertexData.resize(firstVertex + marks * 4, corner);
		IndexData.resize(firstIndex + marks * 6);
		InterfaceVertex *vertex = VertexData.data() + firstVertex;
		uint32_t *index = IndexData.data() + firstIndex;
		auto base = static_cast<uint32_t>(firstVertex);
		for (uint32_t column = 0; column < count.Columns; ++column) {
			const float left = command.Bounds.Min.X + static_cast<float>(column) * command.Tile.X;
			const float right = left + command.Thickness;
			for (uint32_t row = 0; row < count.Rows; ++row, vertex += 4, index += 6, base += 4) {
				const float top = command.Bounds.Min.Y + static_cast<float>(row) * command.Tile.Y;
				const float bottom = top + command.Thickness;
				vertex[0].X = vertex[3].X = left;
				vertex[1].X = vertex[2].X = right;
				vertex[0].Y = vertex[1].Y = top;
				vertex[2].Y = vertex[3].Y = bottom;
				index[0] = index[3] = base;
				index[1] = base + 1;
				index[2] = index[4] = base + 2;
				index[5] = base + 3;
			}
		}
	}

	void InterfaceMesh::PushShape(
		const gui::ShapeRequest &shape,
		const Rect &bounds,
		const Rect &uv,
		uint32_t colour,
		const Rotation &turn,
		bool fades
	) {
		const gui::ShapeEdges edges = gui::ResolveShapeEdges(shape);
		if (!edges.SoftOuter && !edges.SoftInner) {
			if (!edges.Hollow) {
				Push(shape.Bounds, uv, colour, turn);
				return;
			}
			// A square band is four quads, the two long ones holding the corners.
			const Rect &outer = edges.Outer;
			const Rect &inner = edges.Inner;
			Push(Rect{outer.Min, {outer.Max.X, inner.Min.Y}}, uv, colour, turn);
			Push(Rect{{outer.Min.X, inner.Max.Y}, outer.Max}, uv, colour, turn);
			Push(Rect{{outer.Min.X, inner.Min.Y}, {inner.Min.X, inner.Max.Y}}, uv, colour, turn);
			Push(Rect{{inner.Max.X, inner.Min.Y}, {outer.Max.X, inner.Max.Y}}, uv, colour, turn);
			return;
		}

		Shape.Clear();
		gui::TessellateShape(edges, fades ? EDGE_FRINGE : 0.0f, Shape);
		if (!fades) {
			for (gui::ShapeVertex &vertex : Shape.Vertices) {
				vertex.Inside = EDGE_FRINGE;
			}
		}
		if (Ramp != nullptr) {
			for (size_t index = 0; index + 2 < Shape.Indices.size(); index += 3) {
				const std::array<gui::ShapeVertex, 3> triangle{
					Shape.Vertices[Shape.Indices[index]],
					Shape.Vertices[Shape.Indices[index + 1]],
					Shape.Vertices[Shape.Indices[index + 2]],
				};
				PushShaded(triangle, bounds, uv, colour, turn);
			}
			return;
		}
		if (VertexData.size() + Shape.Vertices.size() > MAXIMUM_INTERFACE_VERTICES) return;
		const auto base = static_cast<uint32_t>(VertexData.size());
		for (const gui::ShapeVertex &vertex : Shape.Vertices) {
			PushVertex(vertex, bounds, uv, colour, turn);
		}
		// In place, as a rounded shape has some hundred of these.
		const size_t firstIndex = IndexData.size();
		IndexData.resize(firstIndex + Shape.Indices.size());
		uint32_t *index = IndexData.data() + firstIndex;
		for (const uint32_t corner : Shape.Indices) {
			*index++ = base + corner;
		}
	}

	namespace {
		// How far an edge that is not on whole pixels may fade, in target pixels.
		constexpr float FADE = 1.0f;
		// The covers looked at for one command, and the least pixels along a side of one.
		constexpr size_t MOST_COVERS = 8;
		constexpr float LEAST_COVER = 48.0f;

		Rect Common(const Rect &one, const Rect &other) {
			return {
				{std::max(one.Min.X, other.Min.X), std::max(one.Min.Y, other.Min.Y)},
				{std::min(one.Max.X, other.Max.X), std::min(one.Max.Y, other.Max.Y)},
			};
		}
		bool Empty(const Rect &area) {
			return !(area.Width() > 0.0f && area.Height() > 0.0f);
		}
		Rect Grown(const Rect &area, float by) {
			return {{area.Min.X - by, area.Min.Y - by}, {area.Max.X + by, area.Max.Y + by}};
		}
		bool Holds(const Rect &outer, const Rect &inner) {
			return outer.Min.X <= inner.Min.X && outer.Min.Y <= inner.Min.Y && outer.Max.X >= inner.Max.X &&
				   outer.Max.Y >= inner.Max.Y;
		}

		// Where a command may colour anything, or an empty rectangle.
		Rect Coloured(const gui::DrawCommand &command, float fade) {
			// Text that does not fit runs on past its bounds, and particles fly where they like.
			if (command.Kind == gui::DrawKind::Text || command.Kind == gui::DrawKind::Particles)
				return command.Clip;
			if (command.CornerRadius > 0.0f) fade += command.Underlap;
			Rect area = command.Bounds;
			if (command.Rotation != 0.0f) {
				const Vector2 middle{(area.Min.X + area.Max.X) * 0.5f, (area.Min.Y + area.Max.Y) * 0.5f};
				const float reach = 0.5f * std::hypot(area.Width(), area.Height()) + fade;
				area = {{middle.X - reach, middle.Y - reach}, {middle.X + reach, middle.Y + reach}};
			}
			return Common(Grown(area, fade), command.Clip);
		}

		// Whether a command adds nothing whatever is behind it. Text may have spans of its own.
		bool SeeThrough(const gui::DrawCommand &command) {
			switch (command.Kind) {
			case gui::DrawKind::Rectangle:
			case gui::DrawKind::Outline:
			case gui::DrawKind::Marks:
			case gui::DrawKind::Image:
			case gui::DrawKind::Viewport:
				return command.Transparency >= 1.0f && !command.Shader.IsValid();
			case gui::DrawKind::Text:
			case gui::DrawKind::Particles:
				return false;
			}
			return false;
		}

		// Finds entries of a list whose askers mostly want the last one again or one next to it, as
		// commands, their ranges and their transforms all stand in paint order. A town has thousands
		// of signs, and a look from the front for each command took the square of that.
		template <typename Entry> class Nearby {
		  public:
			explicit Nearby(const std::vector<Entry> &list) : List(list) {}

			// The entry `matches` holds for, or null.
			template <typename Matches> const Entry *Find(const Matches &matches) {
				for (const size_t at : {Last, Last + 1, Last - 1}) {
					if (at >= List.size() || !matches(List[at])) continue;
					Last = at;
					return &List[at];
				}
				const auto found = std::ranges::find_if(List, matches);
				if (found == List.end()) return nullptr;
				Last = static_cast<size_t>(found - List.begin());
				return &*found;
			}

		  private:
			const std::vector<Entry> &List;
			size_t Last = 0;
		};

		// The range a command is in, or null.
		const gui::CollectorRange *RangeOf(Nearby<gui::CollectorRange> &ranges, size_t command) {
			return ranges.Find([&](const gui::CollectorRange &range) {
				return command >= range.First && command < range.First + range.Count;
			});
		}

		// How far a collector's own canvas is stretched into the presentation one.
		Vector2 ScaleOf(Nearby<gui::CollectorTransform> &transforms, ecs::Entity collector) {
			const gui::CollectorTransform *const found =
				transforms.Find([&](const gui::CollectorTransform &transform) {
					return transform.Collector == collector;
				});
			return found != nullptr ? found->Scale : Vector2{1.0f, 1.0f};
		}
	}

	void FindUnseenCommands(const gui::DrawList &list, float density, std::vector<uint8_t> &unseen) {
		ENGINE_PROFILE_CAT("interface unseen", core::ProfileCategory::Interface);
		ENGINE_DELTA("render.interface.unseen.find");
		const size_t count = list.Commands.size();
		unseen.assign(count, 0);
		// The target pixels to a canvas unit where a command lies. Those next to it mostly lie there too.
		Nearby transforms(list.Transforms);
		ecs::Entity scaled = ecs::NULL_ENTITY;
		float pixels = density;
		bool snapped = density == 1.0f;
		const auto measure = [&](ecs::Entity collector) {
			if (collector == scaled) return;
			scaled = collector;
			const Vector2 scale = ScaleOf(transforms, collector);
			pixels = density * std::min(scale.X, scale.Y);
			snapped = density == 1.0f && scale == Vector2{1.0f, 1.0f};
		};
		// A group that is wholly see-through takes all in it along.
		size_t operation = 0, hidden = 0;
		for (size_t index = 0; index < count; ++index) {
			for (; operation < list.Operations.size() && list.Operations[operation].Command <= index;
				 ++operation) {
				const gui::DrawOperation &entry = list.Operations[operation];
				if (entry.Kind == gui::DrawOperationKind::BeginGroup &&
					(hidden > 0 || entry.Transparency >= 1.0f))
					++hidden;
				else if (entry.Kind == gui::DrawOperationKind::EndGroup && hidden > 0)
					--hidden;
			}
			const gui::DrawCommand &command = list.Commands[index];
			bool nothing = hidden > 0 || SeeThrough(command) || Empty(command.Clip);
			if (!nothing && !command.Spatial) {
				measure(command.Collector);
				nothing = pixels > 0.0f && Empty(Coloured(command, FADE / pixels));
			}
			unseen[index] = nothing;
		}

		// From the front to the back, what lies wholly behind one plain rectangle. A mask fades its
		// edge and a group what is in it, so a cover hides nothing past where one opens or closes.
		// Nor past the range of a collector, which keeps its picture while others change.
		std::array<Rect, MOST_COVERS> covers;
		size_t covering = 0, masks = 0;
		operation = list.Operations.size();
		const gui::CollectorRange *range = nullptr;
		Nearby ranges(list.CollectorRanges);
		for (size_t index = count; index-- > 0;) {
			for (; operation > 0 && list.Operations[operation - 1].Command > index; --operation) {
				const gui::DrawOperationKind kind = list.Operations[operation - 1].Kind;
				if (kind == gui::DrawOperationKind::EndMask) ++masks;
				if (kind == gui::DrawOperationKind::BeginMask && masks > 0) --masks;
				covering = 0;
			}
			if (range == nullptr || index < range->First || index >= range->First + range->Count) {
				covering = 0;
				range = RangeOf(ranges, index);
			}
			if (unseen[index] != 0) continue;
			const gui::DrawCommand &command = list.Commands[index];
			if (command.Spatial) continue;
			measure(command.Collector);
			if (!(pixels > 0.0f)) continue;
			// Of two plain rectangles on whole pixels, the same edge falls on the same pixel.
			const bool plain = command.Kind == gui::DrawKind::Rectangle && command.Rotation == 0.0f &&
							   command.CornerRadius <= 0.0f;
			const float fade = snapped && plain ? 0.0f : FADE / pixels;
			const Rect area = Coloured(command, fade);
			if (std::any_of(covers.begin(), covers.begin() + covering, [&](const Rect &cover) {
					return Holds(cover, area);
				})) {
				unseen[index] = 1;
				continue;
			}
			if (!plain || command.Transparency > 0.0f || command.Gradient >= 0 || command.Shader.IsValid() ||
				masks > 0)
				continue;
			const Rect cover = Common(Grown(command.Bounds, -fade), command.Clip);
			if (cover.Width() * pixels < LEAST_COVER || cover.Height() * pixels < LEAST_COVER) continue;
			if (covering < MOST_COVERS) {
				covers[covering++] = cover;
				continue;
			}
			const auto size = [](const Rect &one) { return one.Width() * one.Height(); };
			Rect &least = *std::ranges::min_element(covers, {}, size);
			if (size(least) < size(cover)) least = cover;
		}
	}

	void InterfaceMesh::Build(
		const gui::DrawList &list,
		const GlyphAtlas &atlas,
		const std::function<InterfaceImageInfo(const core::Name &)> &images,
		const std::function<InterfaceImageInfo(ecs::Entity)> &viewports,
		ShapedGlyphAtlas *shapedAtlas,
		const gui::FontPackage *fonts,
		uint64_t shapedUse,
		float density
	) {
		VertexData.clear();
		IndexData.clear();
		BatchData.clear();
		FindUnseenCommands(list, density, Unseen);

		const Vector2 white = atlas.Ready() ? atlas.WhiteTexel() : Vector2{0.0f, 0.0f};
		const Rect solid{white, white};
		const size_t noRange = list.Commands.size();
		// The collector range the last batch belongs to. A retained range draws
		// the batches that start inside it, so no batch may cross its edge.
		size_t batchRange = noRange;
		Nearby ranges(list.CollectorRanges);
		Nearby transforms(list.Transforms);
		struct ActiveMask {
			ecs::Entity Source;
			ecs::Entity Collector;
			InterfaceMask Value;
		};
		std::array<ActiveMask, MAXIMUM_INTERFACE_MASKS> activeMasks{};
		size_t activeMaskCount = 0;
		size_t operation = 0;
		// Whether a group opens or closes before the current command. A group is
		// drawn as its own range, so no batch may run across its edge.
		bool groupEdge = false;
		const auto applyOperations = [&](size_t command) {
			// Of a command that was left out, the next one drawn has it.
			if (command == 0 || Unseen[command - 1] == 0) groupEdge = false;
			while (operation < list.Operations.size() && list.Operations[operation].Command == command) {
				const gui::DrawOperation &entry = list.Operations[operation++];
				if (entry.Kind == gui::DrawOperationKind::BeginGroup ||
					entry.Kind == gui::DrawOperationKind::EndGroup) {
					groupEdge = true;
				} else if (entry.Kind == gui::DrawOperationKind::BeginMask) {
					if (activeMaskCount < MAXIMUM_INTERFACE_MASKS) {
						activeMasks[activeMaskCount++] = {
							entry.Source, entry.Collector, {entry.Bounds, entry.CornerRadius}
						};
					}
				} else if (entry.Kind == gui::DrawOperationKind::EndMask) {
					for (size_t index = activeMaskCount; index-- > 0;) {
						if (activeMasks[index].Source != entry.Source) continue;
						for (size_t move = index + 1; move < activeMaskCount; move++) {
							activeMasks[move - 1] = activeMasks[move];
						}
						activeMaskCount--;
						break;
					}
				}
			}
		};

		for (size_t commandIndex = 0; commandIndex < list.Commands.size(); commandIndex++) {
			applyOperations(commandIndex);
			if (Unseen[commandIndex] != 0) continue;
			const gui::DrawCommand &command = list.Commands[commandIndex];
			const bool textured = command.Kind == gui::DrawKind::Image;
			const bool viewport = command.Kind == gui::DrawKind::Viewport;
			const bool particles = command.Kind == gui::DrawKind::Particles;
			const core::Name image = textured ? command.Image : core::Name{};
			const gui::CollectorRange *const range = RangeOf(ranges, commandIndex);
			const size_t rangeFirst = range != nullptr ? range->First : noRange;
			InterfaceBatch maskState;
			for (size_t index = 0; index < activeMaskCount; index++) {
				const ActiveMask &mask = activeMasks[index];
				if (mask.Collector != command.Collector || maskState.MaskCount == MAXIMUM_INTERFACE_MASKS)
					continue;
				maskState.Masks[maskState.MaskCount++] = mask.Value;
			}
			VertexClip = command.Clip;
			// The engine's shader clips per vertex, so only an authored one, which
			// reads the batch's clip, splits on it.
			const auto clipSplits = [&](const InterfaceBatch &batch) {
				return (batch.Shader.IsValid() || command.Shader.IsValid()) &&
					   !SameClip(batch.Clip, command.Clip);
			};
			const auto beginBatch = [&](uint16_t shapedPage) {
				const bool fresh =
					BatchData.empty() || clipSplits(BatchData.back()) ||
					(groupEdge && BatchData.back().FirstCommand != commandIndex) ||
					batchRange != rangeFirst || BatchData.back().Image != image ||
					BatchData.back().Collector != command.Collector ||
					BatchData.back().Viewport != (viewport ? command.Source : ecs::NULL_ENTITY) ||
					BatchData.back().Particles != (particles ? command.Source : ecs::NULL_ENTITY) ||
					BatchData.back().Shader != command.Shader ||
					BatchData.back().Resample != command.Resample ||
					BatchData.back().ShapedPage != shapedPage || !SameMasks(BatchData.back(), maskState);

				if (!fresh) {
					InterfaceBatch &joined = BatchData.back();
					joined.Clip = Rect{
						{std::min(joined.Clip.Min.X, command.Clip.Min.X),
						 std::min(joined.Clip.Min.Y, command.Clip.Min.Y)},
						{std::max(joined.Clip.Max.X, command.Clip.Max.X),
						 std::max(joined.Clip.Max.Y, command.Clip.Max.Y)},
					};
					return;
				}
				if (!BatchData.empty()) {
					BatchData.back().IndexCount =
						static_cast<uint32_t>(IndexData.size()) - BatchData.back().FirstIndex;
				}
				batchRange = rangeFirst;
				InterfaceBatch batch;
				batch.FirstIndex = static_cast<uint32_t>(IndexData.size());
				batch.FirstCommand = commandIndex;
				batch.Clip = command.Clip;
				batch.Image = image;
				batch.Collector = command.Collector;
				batch.Viewport = viewport ? command.Source : ecs::NULL_ENTITY;
				if (particles) {
					batch.Particles = command.Source;
					batch.Tint = command.Tint;
					batch.Opacity = 1.0f - std::clamp(command.Transparency, 0.0f, 1.0f);
				}
				batch.Shader = command.Shader;
				batch.Resample = command.Resample;
				batch.ShapedPage = shapedPage;
				batch.Masks = maskState.Masks;
				batch.MaskCount = maskState.MaskCount;
				BatchData.push_back(batch);
			};
			beginBatch(UINT16_MAX);

			const uint32_t colour = Packed(command);
			const Rotation turn = TurnOf(command);

			// **Set for the whole command and cleared after it.** A `UIGradient`
			// ramps everything its parent draws - the fill, the image and the
			// text run alike - so it belongs to the command rather than to any
			// one quad, and every push below reads it where it writes a vertex.
			// The index is bounds-checked because the list is a value a caller
			// may have built by hand, and a bad index would read a sequence out
			// of a vector rather than drawing nothing.
			Ramp = command.Gradient >= 0 && static_cast<size_t>(command.Gradient) < list.Gradients.size()
					   ? &list.Gradients[static_cast<size_t>(command.Gradient)]
					   : nullptr;

			const gui::ShapeRequest shape{
				.Bounds = command.Bounds,
				.Radius = command.CornerRadius,
				.Underlap = command.Underlap,
				.Turned = command.Rotation != 0.0f,
				.Snap = density == 1.0f && !command.Spatial &&
						ScaleOf(transforms, command.Collector) == Vector2{1.0f, 1.0f},
			};

			switch (command.Kind) {
			case gui::DrawKind::Rectangle:
				PushShape(shape, command.Bounds, solid, colour, turn, true);
				break;

			case gui::DrawKind::Marks:
				PushMarks(command, white, colour);
				break;

			case gui::DrawKind::Outline: {
				gui::ShapeRequest band = shape;
				band.Thickness = std::max(command.Thickness, 1.0f);
				band.Join = command.Join;
				PushShape(band, command.Bounds, solid, colour, turn, true);
				break;
			}

			case gui::DrawKind::Image:
			case gui::DrawKind::Viewport: {
				const InterfaceImageInfo info =
					command.Kind == gui::DrawKind::Viewport
						? (viewports ? viewports(command.Source) : InterfaceImageInfo{})
						: (images ? images(command.Image) : InterfaceImageInfo{});
				Vector2 source = info.Size;
				Rect uv{
					Vector2{info.Cell.OffsetU, info.Cell.OffsetV},
					Vector2{
						info.Cell.OffsetU + info.Cell.Scale * info.UVMax.X,
						info.Cell.OffsetV + info.Cell.Scale * info.UVMax.Y,
					},
				};

				if (source.X > 0.0f && source.Y > 0.0f && command.Sample.Width() > 0.0f &&
					command.Sample.Height() > 0.0f) {
					uv = Rect{
						Vector2{command.Sample.Min.X / source.X, command.Sample.Min.Y / source.Y},
						Vector2{command.Sample.Max.X / source.X, command.Sample.Max.Y / source.Y},
					};
					source = command.Sample.Size();
				}

				if (command.Scale == gui::ScaleType::Slice && source.X > 0.0f && source.Y > 0.0f) {
					const float left = std::max(command.SliceCenter.Min.X, 0.0f);
					const float top = std::max(command.SliceCenter.Min.Y, 0.0f);
					const float right = std::max(source.X - command.SliceCenter.Max.X, 0.0f);
					const float bottom = std::max(source.Y - command.SliceCenter.Max.Y, 0.0f);
					const float width = command.Bounds.Width();
					const float height = command.Bounds.Height();
					const float shrink = std::min(
						{1.0f,
						 (left + right) > 0.0f ? width / ((left + right) * std::max(command.SliceScale, 0.0f))
											   : 1.0f,
						 (top + bottom) > 0.0f
							 ? height / ((top + bottom) * std::max(command.SliceScale, 0.0f))
							 : 1.0f}
					);
					const float scale = std::max(command.SliceScale, 0.0f) * shrink;
					const float xs[4]{
						command.Bounds.Min.X,
						command.Bounds.Min.X + left * scale,
						command.Bounds.Max.X - right * scale,
						command.Bounds.Max.X,
					};
					const float ys[4]{
						command.Bounds.Min.Y,
						command.Bounds.Min.Y + top * scale,
						command.Bounds.Max.Y - bottom * scale,
						command.Bounds.Max.Y,
					};
					const float us[4]{
						uv.Min.X,
						uv.Min.X + uv.Width() * left / source.X,
						uv.Min.X + uv.Width() * command.SliceCenter.Max.X / source.X,
						uv.Max.X,
					};
					const float vs[4]{
						uv.Min.Y,
						uv.Min.Y + uv.Height() * top / source.Y,
						uv.Min.Y + uv.Height() * command.SliceCenter.Max.Y / source.Y,
						uv.Max.Y,
					};
					for (size_t row = 0; row < 3; row++) {
						for (size_t column = 0; column < 3; column++) {
							if (xs[column + 1] > xs[column] && ys[row + 1] > ys[row]) {
								Push(
									Rect{{xs[column], ys[row]}, {xs[column + 1], ys[row + 1]}},
									Rect{{us[column], vs[row]}, {us[column + 1], vs[row + 1]}},
									colour,
									turn
								);
							}
						}
					}
					break;
				}

				if (command.Scale == gui::ScaleType::Tile) {
					const float tileWidth = command.Tile.X > 0.0f ? command.Tile.X : command.Bounds.Width();
					const float tileHeight = command.Tile.Y > 0.0f ? command.Tile.Y : command.Bounds.Height();
					if (tileWidth > 0.0f && tileHeight > 0.0f) {
						for (float y = command.Bounds.Min.Y; y < command.Bounds.Max.Y; y += tileHeight) {
							for (float x = command.Bounds.Min.X; x < command.Bounds.Max.X; x += tileWidth) {
								const float right = std::min(x + tileWidth, command.Bounds.Max.X);
								const float bottom = std::min(y + tileHeight, command.Bounds.Max.Y);
								const float u = (right - x) / tileWidth;
								const float v = (bottom - y) / tileHeight;
								Push(
									Rect{{x, y}, {right, bottom}},
									Rect{uv.Min, {uv.Min.X + uv.Width() * u, uv.Min.Y + uv.Height() * v}},
									colour,
									turn
								);
							}
						}
					}
					break;
				}

				Rect placed = command.Bounds;
				if ((command.Scale == gui::ScaleType::Fit || command.Scale == gui::ScaleType::Crop) &&
					source.X > 0.0f && source.Y > 0.0f && placed.Width() > 0.0f && placed.Height() > 0.0f) {
					const float boxAspect = placed.Width() / placed.Height();
					const float imageAspect = source.X / source.Y;
					if (command.Scale == gui::ScaleType::Fit) {
						if (imageAspect > boxAspect) {
							const float slack = (placed.Height() - placed.Width() / imageAspect) * 0.5f;
							placed.Min.Y += slack;
							placed.Max.Y -= slack;
						} else {
							const float slack = (placed.Width() - placed.Height() * imageAspect) * 0.5f;
							placed.Min.X += slack;
							placed.Max.X -= slack;
						}
					} else if (imageAspect > boxAspect) {
						const float keep = boxAspect / imageAspect;
						const float slack = uv.Width() * (1.0f - keep) * 0.5f;
						uv.Min.X += slack;
						uv.Max.X -= slack;
					} else {
						const float keep = imageAspect / boxAspect;
						const float slack = uv.Height() * (1.0f - keep) * 0.5f;
						uv.Min.Y += slack;
						uv.Max.Y -= slack;
					}
				}

				gui::ShapeRequest picture = shape;
				picture.Bounds = placed;
				if (!(placed == command.Bounds)) picture.Underlap = 0.0f;
				PushShape(picture, placed, uv, colour, turn, !command.Shader.IsValid());
				break;
			}

			case gui::DrawKind::Particles:
				break;

			case gui::DrawKind::Text: {
				// The compiler has already chosen every glyph position. Rendering this
				// path therefore only resolves coverage and emits quads. It never asks
				// a renderer font atlas to measure or break text a second time. A list
				// compiled without fonts has no positions and takes the path below.
				const bool shapedText = !command.Shaping.Glyphs.empty() || !command.Shaping.Lines.empty();
				if (shapedAtlas != nullptr && fonts != nullptr && shapedText &&
					command.Shaping.Status == gui::TextShapeStatus::Ok && command.TextSize > 0) {
					const Vector2 stretch = ScaleOf(transforms, command.Collector);
					const std::vector<ShapedAtlasGlyph> glyphs = shapedAtlas->Resolve(
						*fonts,
						command.Shaping.Glyphs,
						shapedUse,
						static_cast<float>(command.TextSize),
						density * std::max(stretch.X, stretch.Y)
					);
					std::vector<gui::ShapedLine> lines = command.Shaping.Lines;
					if (lines.empty()) {
						lines.push_back(
							gui::ShapedLine{
								.GlyphCount = static_cast<uint32_t>(command.Shaping.Glyphs.size()),
								.Advance = command.Shaping.Advance,
								.Ascent = static_cast<float>(command.TextSize),
							}
						);
					}
					const float blockHeight =
						lines.back().Baseline + lines.back().Ascent + lines.back().Descent;
					float top = command.Bounds.Min.Y;
					if (command.YAlignment == gui::TextYAlignment::Center) {
						top += (command.Bounds.Height() - blockHeight) * 0.5f;
					} else if (command.YAlignment == gui::TextYAlignment::Bottom) {
						top = command.Bounds.Max.Y - blockHeight;
					}
					const auto lineFor = [&](size_t glyphIndex) -> const gui::ShapedLine & {
						for (const gui::ShapedLine &line : lines) {
							if (glyphIndex >= line.GlyphOffset &&
								glyphIndex < line.GlyphOffset + line.GlyphCount)
								return line;
						}
						return lines.front();
					};

					const auto draw = [&](uint32_t tint, float offsetX, float offsetY, bool styling) {
						for (size_t glyphIndex = 0; glyphIndex < glyphs.size(); glyphIndex++) {
							const ShapedAtlasGlyph &glyph = glyphs[glyphIndex];
							if (!glyph.Present || glyph.Width == 0 || glyph.Height == 0) {
								continue;
							}
							beginBatch(glyph.Page);
							const gui::ShapedGlyph &placed = command.Shaping.Glyphs[glyphIndex];
							const gui::ShapedLine &line = lineFor(glyphIndex);
							float originX = command.Bounds.Min.X;
							if (command.XAlignment == gui::TextXAlignment::Center) {
								originX += (command.Bounds.Width() - line.Advance) * 0.5f;
							} else if (command.XAlignment == gui::TextXAlignment::Right) {
								originX = command.Bounds.Max.X - line.Advance;
							}
							const float baseline = top + line.Baseline + line.Ascent;
							// Coverage was rasterised on whole pixels. A quad between two
							// of them blurs and loses its last row and column.
							const float fine = glyph.Density;
							const float glyphLeft =
								std::round((originX + placed.X) * fine + glyph.OffsetX) / fine + offsetX;
							const float glyphTop =
								std::round((baseline + placed.Y) * fine + glyph.OffsetY) / fine + offsetY;
							const float extent = static_cast<float>(ShapedGlyphAtlas::PAGE_EXTENT);
							Push(
								Rect{
									{glyphLeft, glyphTop},
									{glyphLeft + glyph.Width / fine, glyphTop + glyph.Height / fine}
								},
								Rect{
									{glyph.X / extent, glyph.Y / extent},
									{static_cast<float>(glyph.X + glyph.Width) / extent,
									 static_cast<float>(glyph.Y + glyph.Height) / extent}
								},
								styling ? Packed(placed.Tint, placed.Transparency) : tint,
								turn
							);
						}
					};
					if (command.StrokeTransparency < 1.0f) {
						const uint32_t stroke = Packed(command.StrokeTint, command.StrokeTransparency);
						for (const Vector2 offset : std::array<Vector2, 8>{
								 Vector2{-1.0f, -1.0f},
								 Vector2{0.0f, -1.0f},
								 Vector2{1.0f, -1.0f},
								 Vector2{-1.0f, 0.0f},
								 Vector2{1.0f, 0.0f},
								 Vector2{-1.0f, 1.0f},
								 Vector2{0.0f, 1.0f},
								 Vector2{1.0f, 1.0f},
							 }) {
							draw(stroke, offset.X, offset.Y, false);
						}
					}
					draw(colour, 0.0f, 0.0f, true);
					break;
				}
				if (!atlas.Ready() || command.Text.empty()) {
					break;
				}

				const float atlasPixels = atlas.PixelSize();
				const float requested =
					command.TextSize > 0 ? static_cast<float>(command.TextSize) : atlasPixels;

				RunStyle base;
				base.Face = FaceFor(command.Font);
				base.Scale = requested / atlasPixels;
				base.Colour = colour;

				const float scale = base.Scale;
				const float lineHeight = atlas.LineHeight() * scale * std::max(command.LineHeight, 0.0f);
				const std::vector<Line> lines = LinesOf(command, atlas, base, atlasPixels);
				const float blockHeight = lineHeight * static_cast<float>(lines.size());
				float top = command.Bounds.Min.Y;
				if (command.YAlignment == gui::TextYAlignment::Center) {
					top += (command.Bounds.Height() - blockHeight) * 0.5f;
				} else if (command.YAlignment == gui::TextYAlignment::Bottom) {
					top = command.Bounds.Max.Y - blockHeight;
				}

				constexpr std::string_view dots = "...";

				// **`colouring` is false on the eight stroke passes.** They draw
				// the same glyphs offset by a pixel in each direction, and a span
				// that recoloured them would put a rainbow outline round a word.
				// The face and the size still apply, because an outline has to
				// be the shape of the letter it is outlining.
				const auto draw = [&](uint32_t glyphColour, float offsetX, float offsetY, bool colouring) {
					RunStyle pass = base;
					pass.Colour = glyphColour;

					for (size_t lineIndex = 0; lineIndex < lines.size(); lineIndex++) {
						const Line &line = lines[lineIndex];
						const float lineWidth =
							WidthOfRange(atlas, command, line.Begin, line.End, pass, atlasPixels) +
							(line.Ellipsis ? WidthOf(atlas, pass.Face, dots, pass.Scale) : 0.0f);

						float penX = command.Bounds.Min.X;
						if (command.XAlignment == gui::TextXAlignment::Center) {
							penX += (command.Bounds.Width() - lineWidth) * 0.5f;
						} else if (command.XAlignment == gui::TextXAlignment::Right) {
							penX = command.Bounds.Max.X - lineWidth;
						}
						const float baseline =
							top + static_cast<float>(lineIndex) * lineHeight + atlasPixels * scale;

						// Where the current run of underlined or struck
						// characters started, so a rule is one quad per run
						// rather than one per letter.
						float ruleStart = penX;
						bool ruling = false;
						bool rulingStrike = false;

						const auto closeRule = [&](float endX) {
							if (!ruling || !(endX > ruleStart)) {
								ruling = false;
								return;
							}

							// One tenth of an em, which is the weight every text
							// engine settles on and is thin enough not to close
							// the gaps in a lower-case g.
							const float weight = std::max(requested * 0.1f, 1.0f);
							const float at =
								rulingStrike ? baseline - requested * 0.3f : baseline + requested * 0.1f;
							Push(
								Rect{
									{ruleStart + offsetX, at + offsetY},
									{endX + offsetX, at + weight + offsetY}
								},
								Rect{white, white},
								glyphColour,
								turn
							);
							ruling = false;
						};

						const auto glyphAt =
							[&](Typeface face, float glyphScale, char32_t codepoint, uint32_t tint) {
								const Glyph *glyph = atlas.Find(face, codepoint);
								if (glyph == nullptr) {
									return;
								}
								if (glyph->Width > 0 && glyph->Height > 0) {
									const float left = penX + glyph->OffsetX * glyphScale + offsetX;
									const float glyphTop = baseline + glyph->OffsetY * glyphScale + offsetY;
									const float sheetWidth = static_cast<float>(atlas.Width());
									const float sheetHeight = static_cast<float>(atlas.Height());
									Push(
										Rect{
											{left, glyphTop},
											{left + static_cast<float>(glyph->Width) * glyphScale,
											 glyphTop + static_cast<float>(glyph->Height) * glyphScale},
										},
										Rect{
											{static_cast<float>(glyph->X) / sheetWidth,
											 static_cast<float>(glyph->Y) / sheetHeight},
											{static_cast<float>(glyph->X + glyph->Width) / sheetWidth,
											 static_cast<float>(glyph->Y + glyph->Height) / sheetHeight},
										},
										tint,
										turn
									);
								}
								penX += glyph->Advance * glyphScale;
							};

						for (size_t at = line.Begin; at < line.End; at++) {
							const RunStyle style = StyleAt(command, at, pass, atlasPixels, colouring);
							const bool wants = style.Underline || style.Strike;

							if (wants != ruling || (ruling && style.Strike != rulingStrike)) {
								closeRule(penX);
								if (wants) {
									ruling = true;
									rulingStrike = style.Strike;
									ruleStart = penX;
								}
							}

							glyphAt(
								style.Face,
								style.Scale,
								static_cast<char32_t>(static_cast<unsigned char>(command.Text[at])),
								style.Colour
							);
						}

						closeRule(penX);

						if (line.Ellipsis) {
							for (const char character : dots) {
								glyphAt(
									pass.Face,
									pass.Scale,
									static_cast<char32_t>(static_cast<unsigned char>(character)),
									glyphColour
								);
							}
						}
					}
				};

				if (command.StrokeTransparency < 1.0f) {
					const uint32_t stroke = Packed(command.StrokeTint, command.StrokeTransparency);
					for (const Vector2 offset : std::array<Vector2, 8>{
							 Vector2{-1.0f, -1.0f},
							 Vector2{0.0f, -1.0f},
							 Vector2{1.0f, -1.0f},
							 Vector2{-1.0f, 0.0f},
							 Vector2{1.0f, 0.0f},
							 Vector2{-1.0f, 1.0f},
							 Vector2{0.0f, 1.0f},
							 Vector2{1.0f, 1.0f},
						 }) {
						draw(stroke, offset.X, offset.Y, false);
					}
				}
				draw(colour, 0.0f, 0.0f, true);
				break;
			}
			}

			BatchData.back().IndexCount =
				static_cast<uint32_t>(IndexData.size()) - BatchData.back().FirstIndex;
		}

		// **Cleared, because the pointer is into the caller's list.** Nothing
		// below reads it, and leaving it set would leave a member pointing into a
		// `DrawList` this object does not own once `Build` returns.
		Ramp = nullptr;

		BatchData.erase(
			std::remove_if(
				BatchData.begin(),
				BatchData.end(),
				[](const InterfaceBatch &batch) {
					return batch.IndexCount == 0 && batch.Particles == ecs::NULL_ENTITY;
				}
			),
			BatchData.end()
		);
	}

	void AppendParticleQuads(
		std::span<const effects::InterfaceParticle> particles,
		uint32_t side,
		const FlipbookCell &cell,
		const core::Vector2 &uvMax,
		bool square,
		const InterfaceBatch &batch,
		std::vector<InterfaceVertex> &out
	) {
		const auto channel = [](uint32_t colour, uint32_t shift, float by) {
			const float value = static_cast<float>((colour >> shift) & 0xFFu) * std::clamp(by, 0.0f, 1.0f);
			return static_cast<uint8_t>(value + 0.5f);
		};
		out.reserve(out.size() + particles.size() * 4);
		for (const effects::InterfaceParticle &particle : particles) {
			InterfaceVertex corner;
			corner.R = channel(particle.Colour, 0, batch.Tint.R);
			corner.G = channel(particle.Colour, 8, batch.Tint.G);
			corner.B = channel(particle.Colour, 16, batch.Tint.B);
			corner.A = channel(particle.Colour, 24, batch.Opacity);
			if (particle.Size.X <= 0.0f || particle.Size.Y <= 0.0f) continue;
			const float grown = square ? 1.0f : 0.0f;
			const Vector2 half = particle.Size * 0.5f + Vector2{grown, grown};
			const Vector2 past{grown / particle.Size.X, grown / particle.Size.Y};
			const float reach = half.Magnitude();
			const bool outside = particle.Position.X + reach < batch.Clip.Min.X ||
								 particle.Position.Y + reach < batch.Clip.Min.Y ||
								 particle.Position.X - reach > batch.Clip.Max.X ||
								 particle.Position.Y - reach > batch.Clip.Max.Y;
			if (corner.A == 0 || outside) continue;
			corner.ClipMinX = batch.Clip.Min.X;
			corner.ClipMinY = batch.Clip.Min.Y;
			corner.ClipMaxX = batch.Clip.Max.X;
			corner.ClipMaxY = batch.Clip.Max.Y;

			FlipbookCell shown = cell;
			if (side > 1) {
				shown.Scale = 1.0f / static_cast<float>(side);
				shown.OffsetU = static_cast<float>(particle.Cell % side) * shown.Scale;
				shown.OffsetV = static_cast<float>(particle.Cell / side) * shown.Scale;
			}
			const float left = square ? -past.X : shown.OffsetU * uvMax.X;
			const float top = square ? -past.Y : shown.OffsetV * uvMax.Y;
			const float right = square ? 1.0f + past.X : (shown.OffsetU + shown.Scale) * uvMax.X;
			const float bottom = square ? 1.0f + past.Y : (shown.OffsetV + shown.Scale) * uvMax.Y;

			// Half the quad along its own two axes, turned once for all four corners.
			const float cosine = std::cos(particle.Turn);
			const float sine = std::sin(particle.Turn);
			const Vector2 across{cosine * half.X, sine * half.X};
			const Vector2 down{-sine * half.Y, cosine * half.Y};
			const auto put = [&](float x, float y, float u, float v) {
				corner.X = particle.Position.X + across.X * x + down.X * y;
				corner.Y = particle.Position.Y + across.Y * x + down.Y * y;
				corner.U = u;
				corner.V = v;
				out.push_back(corner);
			};
			put(-1.0f, -1.0f, left, top);
			put(1.0f, -1.0f, right, top);
			put(1.0f, 1.0f, right, bottom);
			put(-1.0f, 1.0f, left, bottom);
		}
	}
}

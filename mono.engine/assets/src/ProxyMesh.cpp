#include <engine/assets/MeshDecimate.hpp>
#include <engine/assets/ProxyMesh.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <tuple>
#include <utility>

namespace engine::assets {
	namespace {
		using core::Vector3;

		// Texels of the smallest square. Its outer ring repeats its edge, so a
		// blended read does not reach into the next square.
		constexpr uint32_t SMALLEST_TILE = 4;
		constexpr uint32_t LARGEST_TILE = 128;
		// Reads across one texel each way.
		constexpr int PROXY_SAMPLES = 4;
		// Below this many triangles a mesh is kept whole.
		constexpr size_t WHOLE_TRIANGLES = 24;
		// A mesh that would keep fewer than this many triangles, or less than this
		// share of them, is drawn on crossed cards instead: a crown of leaves
		// reduced so far is a few leaves.
		constexpr float LEAST_TRIANGLES = 40.0f;
		constexpr float LEAST_SHARE = 0.12f;
		// Texels along a side of one card's view.
		constexpr uint32_t CARD_SIDE = 48;

		struct Rgba {
			float R = 1.0f, G = 1.0f, B = 1.0f, A = 1.0f;
		};

		float ToLinear(uint8_t value) {
			static const std::array<float, 256> TABLE = [] {
				std::array<float, 256> table{};
				for (size_t at = 0; at < table.size(); ++at) {
					const float c = float(at) / 255.0f;
					table[at] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
				}
				return table;
			}();
			return TABLE[value];
		}

		std::byte ToSrgb(float value) {
			const float c = std::clamp(value, 0.0f, 1.0f);
			const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
			return std::byte(uint8_t(std::lround(s * 255.0f)));
		}

		// One texel of a picture, repeated past its edges. A format this does not
		// read is plain white.
		Rgba Texel(const TextureData &image, uint32_t level, float u, float v) {
			if (image.Format != TextureFormat::RGBA8 && image.Format != TextureFormat::RGBA8_LINEAR)
				return {};
			const std::vector<std::byte> &pixels = level == 0 ? image.Pixels : image.Mips[level - 1];
			const uint32_t width = MipExtent(image.Width, level), height = MipExtent(image.Height, level);
			const auto wrap = [](float at, uint32_t side) {
				return std::min(uint32_t((at - std::floor(at)) * float(side)), side - 1);
			};
			const size_t at = (size_t(wrap(v, height)) * width + wrap(u, width)) * 4;
			if (at + 4 > pixels.size()) return {};
			const auto channel = [&](size_t part) {
				const uint8_t value = uint8_t(pixels[at + part]);
				return image.Format == TextureFormat::RGBA8 ? ToLinear(value) : float(value) / 255.0f;
			};
			return {channel(0), channel(1), channel(2), float(uint8_t(pixels[at + 3])) / 255.0f};
		}

		// One triangle on its way into the result, or two that make a
		// parallelogram.
		struct Face {
			// The corner opposite the longest side, the two beside it, and across
			// from it when there are two triangles.
			std::array<MeshVertex, 4> Corners{};
			bool Square = false;
			const TextureData *Texture = nullptr;
			ProxyAlpha Alpha = ProxyAlpha::Overlay;
			std::array<float, 3> Colour{1.0f, 1.0f, 1.0f};
			std::array<float, 3> Surface{1.0f, 1.0f, 1.0f};
			// Metres of the longer side its square runs along.
			float Longest = 0.0f;

			uint32_t Triangles() const {
				return Square ? 2 : 1;
			}
		};

		Vector3 PlaceOf(const MeshVertex &vertex) {
			return {vertex.Position[0], vertex.Position[1], vertex.Position[2]};
		}

		bool SameCorner(const MeshVertex &left, const MeshVertex &right) {
			return std::equal(
					   std::begin(left.Position), std::end(left.Position), std::begin(right.Position)
				   ) &&
				   std::equal(std::begin(left.TexCoord), std::end(left.TexCoord), std::begin(right.TexCoord));
		}

		// One triangle, turned so its longest side is across from the first corner.
		Face TriangleFace(const std::array<MeshVertex, 3> &corners) {
			size_t first = 0;
			float longest = -1.0f;
			for (size_t at = 0; at < 3; ++at) {
				const float across =
					(PlaceOf(corners[(at + 1) % 3]) - PlaceOf(corners[(at + 2) % 3])).MagnitudeSquared();
				if (across > longest) longest = across, first = at;
			}
			Face face;
			for (size_t at = 0; at < 3; ++at)
				face.Corners[at] = corners[(first + at) % 3];
			const Vector3 corner = PlaceOf(face.Corners[0]);
			face.Longest = std::max(
				(PlaceOf(face.Corners[1]) - corner).Magnitude(),
				(PlaceOf(face.Corners[2]) - corner).Magnitude()
			);
			return face;
		}

		// Makes `face` two triangles when `next` completes its parallelogram, on the
		// ground and in the texture both.
		bool Complete(Face &face, const std::array<MeshVertex, 3> &next) {
			const MeshVertex &a = face.Corners[0], &b = face.Corners[1], &c = face.Corners[2];
			for (size_t at = 0; at < 3; ++at) {
				const MeshVertex &d = next[at];
				if (!SameCorner(next[(at + 1) % 3], c) || !SameCorner(next[(at + 2) % 3], b)) continue;
				const Vector3 gap = PlaceOf(a) + PlaceOf(d) - PlaceOf(b) - PlaceOf(c);
				if (gap.Magnitude() > face.Longest * 0.01f) return false;
				float alike = 0.0f;
				for (size_t axis = 0; axis < 3; ++axis)
					alike += a.Normal[axis] * d.Normal[axis];
				if (alike < 0.999f) return false;
				for (size_t axis = 0; axis < 2; ++axis)
					if (std::abs(a.TexCoord[axis] + d.TexCoord[axis] - b.TexCoord[axis] - c.TexCoord[axis]) >
						1e-3f)
						return false;
				face.Corners[3] = d;
				face.Square = true;
				return true;
			}
			return false;
		}

		// The place of a tile that is `texels` wide and starts at `order` along
		// the curve that visits a square's quarters in turn.
		std::pair<uint32_t, uint32_t> MortonPlace(uint64_t order) {
			std::pair<uint32_t, uint32_t> place{0, 0};
			for (uint32_t bit = 0; bit < 16; ++bit) {
				place.first |= uint32_t((order >> (bit * 2)) & 1) << bit;
				place.second |= uint32_t((order >> (bit * 2 + 1)) & 1) << bit;
			}
			return place;
		}

		uint32_t TileOf(const Face &face, float density) {
			if (face.Texture == nullptr) return SMALLEST_TILE;
			const float texels = std::clamp(face.Longest * density, 1.0f, float(LARGEST_TILE)) + 2.0f;
			return std::clamp(std::bit_ceil(uint32_t(std::ceil(texels))), SMALLEST_TILE, LARGEST_TILE);
		}

		// What a texel of its texture makes a face look like. The same sums as the
		// opaque shader's.
		Rgba Shade(const Face &face, const Rgba &read) {
			const auto channel = [&](size_t at, float value) {
				const float part = face.Colour[at], surface = face.Surface[at];
				switch (face.Alpha) {
				case ProxyAlpha::Overlay:
					return part * (1.0f - read.A) + part * value * surface * read.A;
				case ProxyAlpha::TintMask:
					return part * value * (1.0f - read.A + surface * read.A);
				case ProxyAlpha::Cutout:
				case ProxyAlpha::Ignored:
					break;
				}
				return part * value * surface;
			};
			return {
				channel(0, read.R),
				channel(1, read.G),
				channel(2, read.B),
				face.Alpha == ProxyAlpha::Cutout ? read.A : 1.0f
			};
		}

		// Averaging thins a crown of leaves: few texels stay above the cutoff. This
		// scales a tile's alpha until as many are above it as the source covers.
		void KeepCoverage(
			std::vector<std::byte> &pixels, uint32_t side, uint32_t left, uint32_t top, uint32_t tile
		) {
			std::vector<uint8_t> alphas;
			alphas.reserve(size_t(tile) * tile);
			uint64_t sum = 0;
			for (uint32_t y = 0; y < tile; ++y)
				for (uint32_t x = 0; x < tile; ++x) {
					alphas.push_back(uint8_t(pixels[(size_t(top + y) * side + left + x) * 4 + 3]));
					sum += alphas.back();
				}
			const size_t covered = std::min(size_t(sum / 255), alphas.size() - 1);
			if (covered == 0) return;
			std::ranges::nth_element(alphas, alphas.begin() + ptrdiff_t(covered - 1), std::greater{});
			const float least = std::max(float(alphas[covered - 1]), 1.0f);
			if (least >= 128.0f) return;
			for (uint32_t y = 0; y < tile; ++y)
				for (uint32_t x = 0; x < tile; ++x) {
					std::byte &alpha = pixels[(size_t(top + y) * side + left + x) * 4 + 3];
					alpha = std::byte(uint8_t(std::min(float(uint8_t(alpha)) * 130.0f / least, 255.0f)));
				}
		}

		// @return Whether it has holes.
		bool Paint(
			std::vector<std::byte> &pixels,
			uint32_t side,
			uint32_t left,
			uint32_t top,
			uint32_t tile,
			const Face &face
		) {
			// How many of the source's texels one texel here covers picks its mip.
			uint32_t level = 0;
			if (face.Texture != nullptr && face.Texture->IsValid()) {
				float across = 0.0f;
				for (size_t corner = 1; corner < 3; ++corner) {
					const MeshVertex &a = face.Corners[0], &b = face.Corners[corner];
					across = std::max(
						across,
						std::hypot(
							(a.TexCoord[0] - b.TexCoord[0]) * float(face.Texture->Width),
							(a.TexCoord[1] - b.TexCoord[1]) * float(face.Texture->Height)
						)
					);
				}
				const float each = across / float(tile - 2) / float(PROXY_SAMPLES);
				level =
					std::min(each > 1.0f ? uint32_t(std::log2(each)) : 0u, face.Texture->LevelCount() - 1);
			}
			const float inner = float(tile - 2);
			bool holes = false;
			for (uint32_t y = 0; y < tile; ++y) {
				for (uint32_t x = 0; x < tile; ++x) {
					Rgba sum{0.0f, 0.0f, 0.0f, 0.0f};
					const int samples = face.Texture != nullptr ? PROXY_SAMPLES : 1;
					for (int sy = 0; sy < samples; ++sy) {
						for (int sx = 0; sx < samples; ++sx) {
							const float px = float(x) - 1.0f + (float(sx) + 0.5f) / float(samples);
							const float py = float(y) - 1.0f + (float(sy) + 0.5f) / float(samples);
							float b = std::clamp(px / inner, 0.0f, 1.0f),
								  c = std::clamp(py / inner, 0.0f, 1.0f);
							// Past a triangle's long side reads what lies on it.
							if (!face.Square && b + c > 1.0f) {
								const float over = (b + c - 1.0f) * 0.5f;
								b = std::clamp(b - over, 0.0f, 1.0f);
								c = 1.0f - b;
							}
							const float a = 1.0f - b - c;
							Rgba read{1.0f, 1.0f, 1.0f, 1.0f};
							if (face.Texture != nullptr && face.Texture->IsValid())
								read = Texel(
									*face.Texture,
									level,
									a * face.Corners[0].TexCoord[0] + b * face.Corners[1].TexCoord[0] +
										c * face.Corners[2].TexCoord[0],
									a * face.Corners[0].TexCoord[1] + b * face.Corners[1].TexCoord[1] +
										c * face.Corners[2].TexCoord[1]
								);
							read = Shade(face, read);
							// Colour counts by how much of it there is, so a hole's black
							// does not darken the leaf beside it.
							sum.R += read.R * read.A;
							sum.G += read.G * read.A;
							sum.B += read.B * read.A;
							sum.A += read.A;
						}
					}
					const float weight = std::max(sum.A, 1e-6f);
					const size_t at = (size_t(top + y) * side + left + x) * 4;
					pixels[at] = ToSrgb(sum.R / weight);
					pixels[at + 1] = ToSrgb(sum.G / weight);
					pixels[at + 2] = ToSrgb(sum.B / weight);
					pixels[at + 3] = std::byte(uint8_t(
						std::lround(std::clamp(sum.A / float(samples * samples), 0.0f, 1.0f) * 255.0f)
					));
					holes = holes || pixels[at + 3] < std::byte{128};
				}
			}
			if (holes) KeepCoverage(pixels, side, left, top, tile);
			return holes;
		}

		// A mesh drawn on three crossed cards: from the front, from the side and from
		// above.
		struct Cards {
			MeshData Mesh;
			TextureData Picture;
		};

		// Draws every triangle of `mesh` into one view of the cards' picture, the
		// nearest on top. The view looks along `into`, with `right` and `down` its
		// own axes.
		void DrawCard(
			const MeshData &mesh,
			const ProxyPiece &piece,
			size_t view,
			size_t right,
			size_t down,
			size_t into,
			Cards &out,
			std::vector<float> &depths
		) {
			const auto low = mesh.Minimum, high = mesh.Maximum;
			const std::array<float, 3> least{low.X, low.Y, low.Z}, most{high.X, high.Y, high.Z};
			std::ranges::fill(depths, -1e30f);
			const auto place = [&](const MeshVertex &vertex) {
				const auto along = [&](size_t axis) {
					return (vertex.Position[axis] - least[axis]) / std::max(most[axis] - least[axis], 1e-6f);
				};
				return Vector3{
					along(right) * float(CARD_SIDE),
					// Up in the mesh is the top of the picture.
					(down == 1 ? 1.0f - along(down) : along(down)) * float(CARD_SIDE),
					along(into)
				};
			};
			const auto draw =
				[&](uint32_t first, uint32_t count, const float *colour, const TextureData *texture) {
					Face look;
					look.Texture = texture != nullptr && texture->IsValid() ? texture : nullptr;
					look.Alpha = piece.Alpha;
					for (size_t channel = 0; channel < 3; ++channel)
						look.Surface[channel] = piece.Surface[channel] * colour[channel];
					look.Colour = piece.Colour;
					for (uint32_t at = first; at + 2 < first + count; at += 3) {
						const MeshVertex &a = mesh.Vertices[mesh.Indices[at]],
										 &b = mesh.Vertices[mesh.Indices[at + 1]],
										 &c = mesh.Vertices[mesh.Indices[at + 2]];
						const Vector3 pa = place(a), pb = place(b), pc = place(c);
						const float area = (pb.X - pa.X) * (pc.Y - pa.Y) - (pb.Y - pa.Y) * (pc.X - pa.X);
						if (!(std::abs(area) > 1e-9f)) continue;
						uint32_t level = 0;
						if (look.Texture != nullptr) {
							const float texels =
								std::abs(
									(b.TexCoord[0] - a.TexCoord[0]) * (c.TexCoord[1] - a.TexCoord[1]) -
									(b.TexCoord[1] - a.TexCoord[1]) * (c.TexCoord[0] - a.TexCoord[0])
								) *
								float(texture->Width) * float(texture->Height) / std::abs(area);
							level = std::min(
								texels > 1.0f ? uint32_t(0.5f * std::log2(texels)) : 0u,
								texture->LevelCount() - 1
							);
						}
						const auto edge = [](float from) {
							return uint32_t(std::clamp(from, 0.0f, float(CARD_SIDE)));
						};
						const uint32_t x0 = edge(std::floor(std::min({pa.X, pb.X, pc.X}))),
									   x1 = edge(std::ceil(std::max({pa.X, pb.X, pc.X}))),
									   y0 = edge(std::floor(std::min({pa.Y, pb.Y, pc.Y}))),
									   y1 = edge(std::ceil(std::max({pa.Y, pb.Y, pc.Y})));
						for (uint32_t y = y0; y < y1; ++y)
							for (uint32_t x = x0; x < x1; ++x) {
								const float px = float(x) + 0.5f - pa.X, py = float(y) + 0.5f - pa.Y;
								const float wb = (px * (pc.Y - pa.Y) - py * (pc.X - pa.X)) / area;
								const float wc = ((pb.X - pa.X) * py - (pb.Y - pa.Y) * px) / area;
								const float wa = 1.0f - wb - wc;
								if (wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
								const float depth = wa * pa.Z + wb * pb.Z + wc * pc.Z;
								float &nearest = depths[size_t(y) * CARD_SIDE + x];
								if (depth <= nearest) continue;
								Rgba read{1.0f, 1.0f, 1.0f, 1.0f};
								if (look.Texture != nullptr)
									read = Texel(
										*texture,
										level,
										wa * a.TexCoord[0] + wb * b.TexCoord[0] + wc * c.TexCoord[0],
										wa * a.TexCoord[1] + wb * b.TexCoord[1] + wc * c.TexCoord[1]
									);
								read = Shade(look, read);
								if (read.A < 0.5f) continue;
								nearest = depth;
								const size_t to = (size_t(y) * CARD_SIDE * 3 + view * CARD_SIDE + x) * 4;
								out.Picture.Pixels[to] = ToSrgb(read.R);
								out.Picture.Pixels[to + 1] = ToSrgb(read.G);
								out.Picture.Pixels[to + 2] = ToSrgb(read.B);
								out.Picture.Pixels[to + 3] = std::byte{255};
							}
					}
				};
			constexpr float WHITE[4] = {1.0f, 1.0f, 1.0f, 1.0f};
			const auto image = [&](size_t submesh) {
				return submesh < piece.Textures.size() ? piece.Textures[submesh] : nullptr;
			};
			if (mesh.Submeshes.empty()) draw(0, uint32_t(mesh.Indices.size()), WHITE, image(0));
			for (size_t submesh = 0; submesh < mesh.Submeshes.size(); ++submesh) {
				const Submesh &run = mesh.Submeshes[submesh];
				draw(run.FirstIndex, run.IndexCount, run.BaseColour, image(submesh));
			}
		}

		// One card, seen from the side `down` crossed with `right` points to, or from
		// both. Its normals bulge away from the middle, towards whoever looks at
		// that side, so the sun lights the crossed cards like the round thing they
		// stand for: bright on its side and dim on the other.
		void AddCard(
			MeshData &mesh,
			size_t view,
			const Vector3 &corner,
			const Vector3 &right,
			const Vector3 &down,
			bool bothSides
		) {
			const auto unit = [](const Vector3 &of) {
				const float length = of.Magnitude();
				return length > 1e-6f ? of * (1.0f / length) : Vector3{};
			};
			const Vector3 acrossRight = unit(right), acrossDown = unit(down);
			const Vector3 facing = down.Cross(right);
			for (const float side : {1.0f, -1.0f}) {
				const auto base = uint32_t(mesh.Vertices.size());
				for (const auto &[u, v] : {std::pair{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}}) {
					const Vector3 at = corner + right * u + down * v;
					const Vector3 normal = unit(
						unit(facing) * side + acrossRight * (u * 1.4f - 0.7f) + acrossDown * (v * 1.4f - 0.7f)
					);
					MeshVertex vertex{};
					vertex.Position[0] = at.X, vertex.Position[1] = at.Y, vertex.Position[2] = at.Z;
					vertex.Normal[0] = normal.X, vertex.Normal[1] = normal.Y, vertex.Normal[2] = normal.Z;
					vertex.TexCoord[0] = (float(view) + u) / 3.0f, vertex.TexCoord[1] = v;
					mesh.Vertices.push_back(vertex);
				}
				if (side > 0.0f)
					for (const uint32_t index : {0u, 2u, 1u, 0u, 3u, 2u})
						mesh.Indices.push_back(base + index);
				else
					for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u})
						mesh.Indices.push_back(base + index);
				if (!bothSides) return;
			}
		}

		void MakeCards(const ProxyPiece &piece, Cards &out) {
			const MeshData &mesh = *piece.Mesh;
			out.Picture.Width = CARD_SIDE * 3;
			out.Picture.Height = CARD_SIDE;
			out.Picture.Format = TextureFormat::RGBA8;
			out.Picture.Pixels.assign(size_t(CARD_SIDE) * CARD_SIDE * 3 * 4, std::byte{0});
			std::vector<float> depths(size_t(CARD_SIDE) * CARD_SIDE);
			DrawCard(mesh, piece, 0, 0, 1, 2, out, depths);
			DrawCard(mesh, piece, 1, 2, 1, 0, out, depths);
			DrawCard(mesh, piece, 2, 0, 2, 1, out, depths);
			const Vector3 low = mesh.Minimum, size = mesh.Maximum - mesh.Minimum;
			const Vector3 middle = low + size * 0.5f;
			AddCard(out.Mesh, 0, {low.X, low.Y + size.Y, middle.Z}, {size.X, 0, 0}, {0, -size.Y, 0}, true);
			AddCard(out.Mesh, 1, {middle.X, low.Y + size.Y, low.Z}, {0, 0, size.Z}, {0, -size.Y, 0}, true);
			AddCard(out.Mesh, 2, {low.X, middle.Y, low.Z}, {size.X, 0, 0}, {0, 0, size.Z}, false);
			out.Mesh.ComputeBounds();
		}

		// Halves a picture by averaging, colour by alpha.
		std::vector<std::byte> Halve(const std::vector<std::byte> &from, uint32_t side) {
			const uint32_t half = side / 2;
			std::vector<std::byte> out(size_t(half) * half * 4);
			for (uint32_t y = 0; y < half; ++y)
				for (uint32_t x = 0; x < half; ++x) {
					std::array<float, 4> sum{};
					for (uint32_t part = 0; part < 4; ++part) {
						const size_t at = (size_t(y * 2 + part / 2) * side + x * 2 + part % 2) * 4;
						const float alpha = float(uint8_t(from[at + 3])) / 255.0f;
						for (size_t channel = 0; channel < 3; ++channel)
							sum[channel] += ToLinear(uint8_t(from[at + channel])) * alpha;
						sum[3] += alpha;
					}
					const size_t at = (size_t(y) * half + x) * 4;
					for (size_t channel = 0; channel < 3; ++channel)
						out[at + channel] = ToSrgb(sum[channel] / std::max(sum[3], 1e-6f));
					out[at + 3] = std::byte(uint8_t(std::lround(sum[3] * 0.25f * 255.0f)));
				}
			return out;
		}
	}

	bool BuildProxyMesh(
		std::span<const ProxyPiece> pieces,
		const ProxyOptions &options,
		std::string_view texture,
		ProxyMesh &out
	) {
		out = {};
		// What stays, and how far it all has to come down.
		std::vector<const ProxyPiece *> kept;
		uint64_t whole = 0, reducible = 0;
		for (const ProxyPiece &piece : pieces) {
			if (piece.Mesh == nullptr || !piece.Mesh->IsValid()) continue;
			const Vector3 size = (piece.Mesh->Maximum - piece.Mesh->Minimum) * piece.Scale;
			const uint64_t count = piece.Mesh->Indices.size() / 3;
			out.SourceTriangles += uint32_t(count);
			if (!(std::max({std::abs(size.X), std::abs(size.Y), std::abs(size.Z)}) >=
				  options.SmallestPiece)) {
				++out.LeftOut;
				continue;
			}
			kept.push_back(&piece);
			(count <= WHOLE_TRIANGLES ? whole : reducible) += count;
		}
		if (kept.empty()) return false;
		const uint64_t room = options.MaximumTriangles > whole ? options.MaximumTriangles - whole : 0;
		const float ratio =
			reducible > room ? std::max(float(double(room) / double(reducible)), 0.01f) : 1.0f;

		std::map<const MeshData *, MeshData> reduced;
		using CardLook = std::tuple<
			const MeshData *,
			std::array<float, 3>,
			std::array<float, 3>,
			ProxyAlpha,
			std::vector<const TextureData *>>;
		// Never moved, because faces point at their pictures.
		std::map<CardLook, Cards> cards;
		std::vector<Face> faces;
		uint64_t triangles = 0;
		for (const ProxyPiece *piece : kept) {
			const MeshData *mesh = piece->Mesh;
			const size_t count = mesh->Indices.size() / 3;
			const Cards *card = nullptr;
			if (count > WHOLE_TRIANGLES && ratio < 1.0f &&
				(ratio < LEAST_SHARE || float(count) * ratio < LEAST_TRIANGLES)) {
				const auto [found, made] = cards.try_emplace(
					CardLook{mesh, piece->Colour, piece->Surface, piece->Alpha, piece->Textures}
				);
				if (made) MakeCards(*piece, found->second);
				card = &found->second;
				mesh = &card->Mesh;
			} else if (ratio < 1.0f && count > WHOLE_TRIANGLES) {
				const auto [found, made] = reduced.try_emplace(mesh);
				if (made && !ReduceMesh(*mesh, ratio, found->second)) found->second = {};
				if (!found->second.Indices.empty()) mesh = &found->second;
			}
			const auto take = [&](uint32_t first,
								  uint32_t count,
								  const float *colour,
								  const TextureData *texture) {
				const auto corners = [&](uint32_t at) {
					std::array<MeshVertex, 3> out{};
					for (size_t corner = 0; corner < 3; ++corner) {
						MeshVertex vertex = mesh->Vertices[mesh->Indices[at + corner]];
						const Vector3 place =
							piece->Frame.PointToWorldSpace((PlaceOf(vertex) - piece->Middle) * piece->Scale);
						const auto over = [](float value, float by) {
							return by != 0.0f ? value / by : 0.0f;
						};
						Vector3 normal = piece->Frame.VectorToWorldSpace(
							{over(vertex.Normal[0], piece->Scale.X),
							 over(vertex.Normal[1], piece->Scale.Y),
							 over(vertex.Normal[2], piece->Scale.Z)}
						);
						normal = normal.MagnitudeSquared() > 0.0f ? normal.Unit() : Vector3{0.0f, 1.0f, 0.0f};
						vertex.Position[0] = place.X, vertex.Position[1] = place.Y,
						vertex.Position[2] = place.Z;
						vertex.Normal[0] = normal.X, vertex.Normal[1] = normal.Y, vertex.Normal[2] = normal.Z;
						std::fill(std::begin(vertex.Joints), std::end(vertex.Joints), uint16_t(0));
						std::fill(std::begin(vertex.Weights), std::end(vertex.Weights), uint16_t(0));
						out[corner] = vertex;
					}
					return out;
				};
				for (uint32_t at = first; at + 2 < first + count; at += 3) {
					Face face = TriangleFace(corners(at));
					if (!std::isfinite(face.Longest) || face.Longest <= 1e-4f) continue;
					if (at + 5 < first + count && Complete(face, corners(at + 3))) at += 3;
					face.Texture = texture != nullptr && texture->IsValid() ? texture : nullptr;
					face.Alpha = card != nullptr ? ProxyAlpha::Cutout : piece->Alpha;
					// A card's picture has the piece's colours in it already.
					for (size_t channel = 0; card == nullptr && channel < 3; ++channel) {
						// A run's own colour multiplies its texture, as the shader has it.
						face.Colour[channel] = piece->Colour[channel];
						face.Surface[channel] = piece->Surface[channel] * colour[channel];
					}
					triangles += face.Triangles();
					faces.push_back(face);
				}
			};
			constexpr float WHITE[4] = {1.0f, 1.0f, 1.0f, 1.0f};
			const auto image = [&](size_t submesh) {
				return submesh < piece->Textures.size() ? piece->Textures[submesh] : nullptr;
			};
			if (mesh->Submeshes.empty())
				take(0, uint32_t(mesh->Indices.size()), WHITE, card != nullptr ? &card->Picture : image(0));
			for (size_t submesh = 0; submesh < mesh->Submeshes.size(); ++submesh) {
				const Submesh &run = mesh->Submeshes[submesh];
				take(run.FirstIndex, run.IndexCount, run.BaseColour, image(submesh));
			}
			++out.Pieces;
		}
		if (faces.empty()) return false;
		if (triangles > options.MaximumTriangles) {
			// A crowd of boxes has nothing to reduce, so what shows least goes.
			std::ranges::stable_sort(faces, std::greater{}, &Face::Longest);
			while (triangles > options.MaximumTriangles && !faces.empty()) {
				triangles -= faces.back().Triangles();
				faces.pop_back();
			}
			if (faces.empty()) return false;
		}

		// Faces that look alike share a square, at the size the largest needs.
		struct Tile {
			uint32_t Face = 0;
			uint32_t Texels = 0;
		};
		using Look = std::pair<const TextureData *, std::array<float, 14>>;
		const auto lookOf = [](const Face &face) {
			Look look{face.Texture, {}};
			auto at = look.second.begin();
			at = std::ranges::copy(face.Colour, at).out;
			at = std::ranges::copy(face.Surface, at).out;
			*at++ = float(face.Alpha);
			if (face.Texture == nullptr) return look;
			*at++ = face.Square ? 1.0f : 0.0f;
			// Where a repeat of the texture starts makes no difference.
			const float u = std::floor(face.Corners[0].TexCoord[0]),
						v = std::floor(face.Corners[0].TexCoord[1]);
			for (size_t corner = 0; corner < 3; ++corner) {
				*at++ = face.Corners[corner].TexCoord[0] - u;
				*at++ = face.Corners[corner].TexCoord[1] - v;
			}
			return look;
		};
		std::map<Look, uint32_t> looks;
		std::vector<Tile> tiles;
		std::vector<uint32_t> tileOf(faces.size());
		float density = std::max(options.TexelsPerMetre, 0.01f);
		uint32_t side = SMALLEST_TILE;
		const uint32_t limit = std::clamp(std::bit_floor(options.MaximumSide), SMALLEST_TILE, 8192u);
		for (int round = 0;; ++round) {
			tiles.clear();
			looks.clear();
			for (uint32_t face = 0; face < faces.size(); ++face) {
				const auto [found, made] = looks.try_emplace(lookOf(faces[face]), uint32_t(tiles.size()));
				tileOf[face] = found->second;
				if (made) tiles.push_back({face, 0});
				Tile &tile = tiles[found->second];
				tile.Texels = std::max(tile.Texels, TileOf(faces[face], density));
			}
			uint64_t area = 0;
			for (const Tile &tile : tiles)
				area += uint64_t(tile.Texels) * tile.Texels;
			side = SMALLEST_TILE;
			while (side < limit && uint64_t(side) * side < area)
				side *= 2;
			if (uint64_t(side) * side >= area) break;
			density *= 0.5f;
			// Every square is the smallest and there is still no room: fewer faces.
			if (round >= 12) {
				const size_t fitting = size_t(side / SMALLEST_TILE) * (side / SMALLEST_TILE);
				std::ranges::stable_sort(faces, std::greater{}, &Face::Longest);
				faces.resize(std::min(faces.size(), fitting));
			}
			if (round >= 16) return false;
		}
		// Largest first along the curve: each lands on a multiple of its size.
		std::vector<uint32_t> order(tiles.size());
		for (uint32_t at = 0; at < order.size(); ++at)
			order[at] = at;
		std::ranges::stable_sort(order, std::greater{}, [&](uint32_t at) { return tiles[at].Texels; });
		std::vector<std::pair<uint32_t, uint32_t>> places(tiles.size());
		out.Picture.Width = out.Picture.Height = side;
		out.Picture.Format = TextureFormat::RGBA8;
		out.Picture.Pixels.assign(size_t(side) * side * 4, std::byte{0});
		uint64_t cursor = 0;
		for (const uint32_t at : order) {
			const Tile &tile = tiles[at];
			places[at] = MortonPlace(cursor);
			cursor += uint64_t(tile.Texels) * tile.Texels;
			out.HasHoles |= Paint(
				out.Picture.Pixels, side, places[at].first, places[at].second, tile.Texels, faces[tile.Face]
			);
		}
		// Down to where the smallest square is one texel.
		std::vector<std::byte> level = out.Picture.Pixels;
		for (uint32_t extent = side; extent > side / SMALLEST_TILE && extent > 1; extent /= 2) {
			level = Halve(level, extent);
			out.Picture.Mips.push_back(level);
		}

		out.Mesh.Vertices.reserve(faces.size() * 3);
		out.Mesh.Indices.reserve(faces.size() * 3);
		std::map<std::array<uint32_t, 8>, uint32_t> welded;
		for (uint32_t face = 0; face < faces.size(); ++face) {
			const uint32_t tile = tileOf[face];
			const float texels = float(tiles[tile].Texels);
			const float left = float(places[tile].first), top = float(places[tile].second);
			const bool flat = faces[face].Texture == nullptr;
			std::array<uint32_t, 4> indices{};
			for (uint32_t corner = 0; corner < (faces[face].Square ? 4u : 3u); ++corner) {
				MeshVertex vertex = faces[face].Corners[corner];
				const float edge = 1.0f / texels;
				const float u = flat ? 0.5f : corner == 1 || corner == 3 ? 1.0f - edge : edge;
				const float v = flat ? 0.5f : corner >= 2 ? 1.0f - edge : edge;
				vertex.TexCoord[0] = (left + u * texels) / float(side);
				vertex.TexCoord[1] = (top + v * texels) / float(side);
				std::array<uint32_t, 8> key{};
				for (size_t part = 0; part < 3; ++part) {
					key[part] = std::bit_cast<uint32_t>(vertex.Position[part]);
					key[part + 3] = std::bit_cast<uint32_t>(vertex.Normal[part]);
				}
				key[6] = std::bit_cast<uint32_t>(vertex.TexCoord[0]);
				key[7] = std::bit_cast<uint32_t>(vertex.TexCoord[1]);
				const auto [found, made] = welded.try_emplace(key, uint32_t(out.Mesh.Vertices.size()));
				if (made) out.Mesh.Vertices.push_back(vertex);
				indices[corner] = found->second;
			}
			out.Mesh.Indices.insert(out.Mesh.Indices.end(), {indices[0], indices[1], indices[2]});
			if (faces[face].Square)
				out.Mesh.Indices.insert(out.Mesh.Indices.end(), {indices[1], indices[3], indices[2]});
		}
		Submesh run;
		run.IndexCount = uint32_t(out.Mesh.Indices.size());
		run.Texture = texture;
		out.Mesh.Submeshes.push_back(std::move(run));
		out.Mesh.ComputeBounds();
		return out.Mesh.IsValid();
	}
}

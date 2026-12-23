#include "SceneBuilder.hpp"

#include "Importers.hpp"

#include <engine/core/types/CFrame.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <tuple>

namespace engine::bake::detail {

	namespace {
		using Three = std::array<double, 3>;

		Three Minus(const Three &a, const Three &b) {
			return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
		}
		Three Cross(const Three &a, const Three &b) {
			return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
		}
		double Dot(const Three &a, const Three &b) {
			return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
		}
		void Accumulate(Three &into, const Three &value) {
			for (size_t axis = 0; axis < 3; axis++)
				into[axis] += value[axis];
		}
		// Unit length, or `fallback` for a vector with no direction.
		Three Unit(const Three &value, const Three &fallback) {
			const double length = std::sqrt(Dot(value, value));
			if (!(length > 1e-20)) return fallback;
			return {value[0] / length, value[1] / length, value[2] / length};
		}

		// Newell's area vector: right for any planar outline, concave or not.
		Three AreaVector(const std::vector<Three> &corners) {
			Three sum{};
			for (size_t at = 0; at < corners.size(); at++) {
				const Three &a = corners[at];
				const Three &b = corners[(at + 1) % corners.size()];
				sum[0] += (a[1] - b[1]) * (a[2] + b[2]);
				sum[1] += (a[2] - b[2]) * (a[0] + b[0]);
				sum[2] += (a[0] - b[0]) * (a[1] + b[1]);
			}
			return sum;
		}

		// What makes two corners one vertex.
		struct CornerKey {
			uint32_t Point = 0;
			std::array<uint32_t, 5> Bits{};
			bool operator==(const CornerKey &) const = default;
		};
		struct CornerKeyHash {
			size_t operator()(const CornerKey &key) const {
				uint64_t hash = 0x9E3779B97F4A7C15ull ^ key.Point;
				for (const uint32_t bits : key.Bits) {
					hash ^= bits;
					hash *= 0xBF58476D1CE4E5B9ull;
					hash ^= hash >> 29;
				}
				return static_cast<size_t>(hash);
			}
		};

		// Minus zero and zero are one value to a vertex key.
		float Plain(double value) {
			const float narrow = static_cast<float>(value);
			return narrow == 0.0f ? 0.0f : narrow;
		}

		// A rigid frame and the length of each axis it dropped.
		core::CFrame FrameOf(const SceneMatrix &matrix) {
			const auto column = [&matrix](int index) {
				return core::Vector3(
					static_cast<float>(matrix.At(0, index)),
					static_cast<float>(matrix.At(1, index)),
					static_cast<float>(matrix.At(2, index))
				);
			};
			const core::Vector3 right = column(0);
			const core::Vector3 up = column(1);
			const float rightLength = right.Magnitude();
			const float upLength = up.Magnitude();
			if (!(rightLength > 1e-8f) || !(upLength > 1e-8f)) return core::CFrame(column(3));
			return core::CFrame::FromMatrix(column(3), right * (1.0f / rightLength), up * (1.0f / upLength));
		}

		std::string Clipped(const std::string &name, size_t limit) {
			if (name.size() <= limit) return name;
			size_t end = limit;
			// Never through a UTF-8 character.
			while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0u) == 0x80u)
				end--;
			return name.substr(0, end);
		}
	}

	SceneMatrix SceneMatrix::operator*(const SceneMatrix &other) const {
		SceneMatrix out;
		for (int column = 0; column < 4; column++)
			for (int row = 0; row < 4; row++) {
				double sum = 0.0;
				for (int inner = 0; inner < 4; inner++)
					sum += At(row, inner) * other.At(inner, column);
				out.At(row, column) = sum;
			}
		return out;
	}

	std::array<double, 3> SceneMatrix::Point(double x, double y, double z) const {
		return {
			At(0, 0) * x + At(0, 1) * y + At(0, 2) * z + At(0, 3),
			At(1, 0) * x + At(1, 1) * y + At(1, 2) * z + At(1, 3),
			At(2, 0) * x + At(2, 1) * y + At(2, 2) * z + At(2, 3),
		};
	}

	double SceneMatrix::Determinant() const {
		return At(0, 0) * (At(1, 1) * At(2, 2) - At(1, 2) * At(2, 1)) -
			   At(0, 1) * (At(1, 0) * At(2, 2) - At(1, 2) * At(2, 0)) +
			   At(0, 2) * (At(1, 0) * At(2, 1) - At(1, 1) * At(2, 0));
	}

	SceneMatrix SceneMatrix::Inverse() const {
		const double determinant = Determinant();
		if (determinant == 0.0 || !std::isfinite(determinant)) return {};
		SceneMatrix out;
		for (int row = 0; row < 3; row++)
			for (int column = 0; column < 3; column++) {
				const int a = (column + 1) % 3;
				const int b = (column + 2) % 3;
				const int c = (row + 1) % 3;
				const int d = (row + 2) % 3;
				out.At(row, column) = (At(a, c) * At(b, d) - At(a, d) * At(b, c)) / determinant;
			}
		const std::array<double, 3> moved = [&] {
			SceneMatrix turn = out;
			return turn.Point(At(0, 3), At(1, 3), At(2, 3));
		}();
		for (int axis = 0; axis < 3; axis++)
			out.At(axis, 3) = -moved[static_cast<size_t>(axis)];
		return out;
	}

	SceneMatrix SceneMatrix::Translation(double x, double y, double z) {
		SceneMatrix out;
		out.At(0, 3) = x;
		out.At(1, 3) = y;
		out.At(2, 3) = z;
		return out;
	}

	SceneMatrix SceneMatrix::Scale(double x, double y, double z) {
		SceneMatrix out;
		out.At(0, 0) = x;
		out.At(1, 1) = y;
		out.At(2, 2) = z;
		return out;
	}

	SceneMatrix SceneMatrix::Turn(int axis, double radians) {
		SceneMatrix out;
		const int a = (axis + 1) % 3;
		const int b = (axis + 2) % 3;
		const double sine = std::sin(radians);
		const double cosine = std::cos(radians);
		out.At(a, a) = cosine;
		out.At(b, b) = cosine;
		out.At(b, a) = sine;
		out.At(a, b) = -sine;
		return out;
	}

	void Triangulate(const std::vector<Three> &corners, std::vector<std::array<uint32_t, 3>> &out) {
		const size_t count = corners.size();
		if (count < 3) return;
		const auto fan = [&out](const std::vector<uint32_t> &left) {
			for (size_t at = 2; at < left.size(); at++)
				out.push_back({left[0], left[at - 1], left[at]});
		};
		std::vector<uint32_t> left(count);
		for (uint32_t at = 0; at < count; at++)
			left[at] = at;
		const Three normal = AreaVector(corners);
		if (count == 3 || count > MAXIMUM_CLIPPED_CORNERS || !(Dot(normal, normal) > 0.0)) {
			fan(left);
			return;
		}
		const auto turn = [&](uint32_t a, uint32_t b, uint32_t c) {
			return Dot(Cross(Minus(corners[b], corners[a]), Minus(corners[c], corners[b])), normal);
		};
		while (left.size() > 3) {
			bool clipped = false;
			for (size_t at = 0; at < left.size(); at++) {
				// Offset by one so a convex polygon comes out as the plain fan.
				const size_t ear = (at + 1) % left.size();
				const uint32_t a = left[(ear + left.size() - 1) % left.size()];
				const uint32_t b = left[ear];
				const uint32_t c = left[(ear + 1) % left.size()];
				if (!(turn(a, b, c) > 0.0)) continue;
				bool blocked = false;
				for (const uint32_t other : left) {
					if (other == a || other == b || other == c) continue;
					if (turn(a, b, other) >= 0.0 && turn(b, c, other) >= 0.0 && turn(c, a, other) >= 0.0) {
						blocked = true;
						break;
					}
				}
				if (blocked) continue;
				out.push_back({a, b, c});
				left.erase(left.begin() + static_cast<std::ptrdiff_t>(ear));
				clipped = true;
				break;
			}
			if (!clipped) break;
		}
		fan(left);
	}

	void PackJointWeights(const std::vector<JointWeight> &influences, assets::MeshVertex &vertex) {
		std::vector<JointWeight> joined;
		for (const JointWeight &influence : influences) {
			const auto same = std::find_if(joined.begin(), joined.end(), [&](const JointWeight &entry) {
				return entry.Joint == influence.Joint;
			});
			if (same != joined.end())
				same->Weight += influence.Weight;
			else
				joined.push_back(influence);
		}
		while (joined.size() > 4) {
			// The lightest goes, and of equals the last.
			size_t lightest = 0;
			for (size_t at = 1; at < joined.size(); at++)
				if (joined[at].Weight <= joined[lightest].Weight) lightest = at;
			joined.erase(joined.begin() + static_cast<std::ptrdiff_t>(lightest));
		}
		double total = 0.0;
		for (const JointWeight &influence : joined)
			total += influence.Weight;
		if (!(total > 0.0)) return;

		int32_t quantised = 0;
		size_t heaviest = 0;
		for (size_t slot = 0; slot < joined.size(); slot++) {
			vertex.Joints[slot] = joined[slot].Joint;
			vertex.Weights[slot] = static_cast<uint16_t>(std::lround(joined[slot].Weight / total * 65535.0));
			quantised += vertex.Weights[slot];
			if (joined[slot].Weight > joined[heaviest].Weight) heaviest = slot;
		}
		// The heaviest takes the rounding remainder.
		vertex.Weights[heaviest] = static_cast<uint16_t>(vertex.Weights[heaviest] + 65535 - quantised);
	}

	namespace {
		// Smooth normals that stop at sharp edges, one per corner.
		//
		// Corners around a point join across every edge that two smooth faces
		// share and nobody marked, so each fan between creases gets one normal.
		std::vector<Three> CreasedNormals(
			const ScenePiece &piece, const std::vector<Three> &areas, const std::vector<uint8_t> &flat
		) {
			struct Side {
				uint32_t Low, High, AtLow, AtHigh, Face;
			};
			std::vector<Side> sides;
			sides.reserve(piece.CornerPoints.size());
			for (uint32_t face = 0; face + 1 < piece.FaceStarts.size(); face++) {
				const uint32_t begin = piece.FaceStarts[face], end = piece.FaceStarts[face + 1];
				for (uint32_t corner = begin; corner < end; corner++) {
					const uint32_t next = corner + 1 == end ? begin : corner + 1;
					const uint32_t a = piece.CornerPoints[corner], b = piece.CornerPoints[next];
					sides.push_back(a < b ? Side{a, b, corner, next, face} : Side{b, a, next, corner, face});
				}
			}
			std::sort(sides.begin(), sides.end(), [](const Side &a, const Side &b) {
				return std::tie(a.Low, a.High, a.Face, a.AtLow) < std::tie(b.Low, b.High, b.Face, b.AtLow);
			});

			std::vector<uint32_t> group(piece.CornerPoints.size());
			for (uint32_t at = 0; at < group.size(); at++)
				group[at] = at;
			const auto root = [&group](uint32_t at) {
				while (group[at] != at) {
					group[at] = group[group[at]];
					at = group[at];
				}
				return at;
			};
			const auto join = [&](uint32_t a, uint32_t b) {
				a = root(a);
				b = root(b);
				group[std::max(a, b)] = std::min(a, b);
			};
			const double limit = std::cos(piece.SmoothAngle);
			for (size_t at = 0; at + 1 < sides.size(); at++) {
				const Side &a = sides[at];
				const Side &b = sides[at + 1];
				if (a.Low != b.Low || a.High != b.High) continue;
				if (flat[a.Face] || flat[b.Face]) continue;
				if (std::binary_search(
						piece.SharpEdges.begin(),
						piece.SharpEdges.end(),
						std::array<uint32_t, 2>{a.Low, a.High}
					))
					continue;
				if (piece.SmoothAngle < 3.14159) {
					const Three left = Unit(areas[a.Face], {});
					const Three right = Unit(areas[b.Face], {});
					if (Dot(left, right) < limit) continue;
				}
				join(a.AtLow, b.AtLow);
				join(a.AtHigh, b.AtHigh);
			}

			std::vector<Three> sums(group.size(), Three{});
			for (uint32_t face = 0; face + 1 < piece.FaceStarts.size(); face++)
				for (uint32_t corner = piece.FaceStarts[face]; corner < piece.FaceStarts[face + 1]; corner++)
					Accumulate(sums[root(corner)], areas[face]);
			std::vector<Three> normals(group.size());
			for (uint32_t corner = 0; corner < group.size(); corner++)
				normals[corner] = sums[root(corner)];
			return normals;
		}
	}

	SceneBuilder::Run &SceneBuilder::RunOf(uint32_t material) {
		for (Run &run : Runs)
			if (run.Material == material) return run;
		Runs.push_back({material, {}});
		return Runs.back();
	}

	void NoteExtraMorphs(ImportedModel &model, const std::string &node, size_t extra) {
		if (extra == 0) return;
		model.Notes.push_back(
			{ImportSeverity::Warning,
			 node,
			 "has " + std::to_string(extra) + " shape keys past the " +
				 std::to_string(assets::Mesh::MAXIMUM_MORPH_TARGETS) + " a mesh holds; they are left out"}
		);
	}

	bool SceneBuilder::AddMorph(ScenePiece &piece, SceneMorph morph, ImportNote &failure) {
		MorphPoints += morph.Points.size();
		if (MorphPoints > assets::Mesh::MAXIMUM_MORPH_DELTAS) {
			failure = {
				ImportSeverity::Error, piece.Node, "its shape keys move more points than a mesh holds"
			};
			return false;
		}
		piece.Morphs.push_back(std::move(morph));
		return true;
	}

	bool SceneBuilder::Add(const ScenePiece &piece, ImportNote &failure) {
		const auto refuse = [&](std::string reason) {
			failure = {ImportSeverity::Error, piece.Node, std::move(reason)};
			return false;
		};
		if (piece.FaceStarts.size() < 2) return true;
		const size_t faces = piece.FaceStarts.size() - 1;
		const size_t corners = piece.CornerPoints.size();
		if (piece.Points.size() > MAXIMUM_IMPORTED_VERTICES || corners > MAXIMUM_IMPORTED_INDICES)
			return refuse("more geometry than a mesh holds");
		if (piece.FaceStarts.front() != 0 || piece.FaceStarts.back() != corners)
			return refuse("its faces do not cover its corners");
		for (size_t face = 0; face < faces; face++)
			if (piece.FaceStarts[face] > piece.FaceStarts[face + 1])
				return refuse("face " + std::to_string(face) + " starts after it ends");
		for (size_t corner = 0; corner < corners; corner++)
			if (piece.CornerPoints[corner] >= piece.Points.size())
				return refuse(
					"corner " + std::to_string(corner) + " names vertex " +
					std::to_string(piece.CornerPoints[corner]) + " of " + std::to_string(piece.Points.size())
				);
		const bool haveNormals = piece.CornerNormals.size() == corners;
		const bool haveTexCoords = piece.CornerTexCoords.size() == corners;
		const bool mirrored = piece.Transform.Determinant() < 0.0;

		std::vector<Three> points(piece.Points.size());
		for (size_t at = 0; at < points.size(); at++) {
			points[at] = piece.Transform.Point(piece.Points[at][0], piece.Points[at][1], piece.Points[at][2]);
			for (const double value : points[at])
				if (!std::isfinite(static_cast<float>(value)))
					return refuse("vertex " + std::to_string(at) + " is not a finite position");
		}

		// Face normals from the placed points, so a mirrored object needs no
		// second rule: its outline already turns the other way.
		const auto areaOf = [&](const std::vector<Three> &at, size_t face, std::vector<Three> &outline) {
			outline.clear();
			for (uint32_t corner = piece.FaceStarts[face]; corner < piece.FaceStarts[face + 1]; corner++)
				outline.push_back(at[piece.CornerPoints[corner]]);
			if (mirrored) std::reverse(outline.begin(), outline.end());
			return AreaVector(outline);
		};
		const auto isFlat = [&](size_t face) { return face < piece.FaceFlat.size() && piece.FaceFlat[face]; };
		const auto smoothOver = [&](const std::vector<Three> &at) {
			std::vector<Three> sums(at.size(), Three{});
			std::vector<Three> outline;
			for (size_t face = 0; face < faces; face++) {
				if (isFlat(face)) continue;
				const Three area = areaOf(at, face, outline);
				for (uint32_t corner = piece.FaceStarts[face]; corner < piece.FaceStarts[face + 1]; corner++)
					Accumulate(sums[piece.CornerPoints[corner]], area);
			}
			return sums;
		};
		std::vector<Three> smooth;
		if (!haveNormals || !piece.Morphs.empty()) smooth = smoothOver(points);
		std::vector<Three> creased;
		if (!haveNormals && (!piece.SharpEdges.empty() || piece.SmoothAngle < 3.14159)) {
			std::vector<Three> areas(faces);
			std::vector<uint8_t> flat(faces);
			std::vector<Three> scratch;
			for (size_t face = 0; face < faces; face++) {
				areas[face] = areaOf(points, face, scratch);
				flat[face] = isFlat(face) ? 1 : 0;
			}
			creased = CreasedNormals(piece, areas, flat);
		}

		// Normals turn by the cofactor matrix, which is right for any scale and
		// flips with a mirror.
		SceneMatrix cofactor;
		for (int row = 0; row < 3; row++)
			for (int column = 0; column < 3; column++) {
				const int a = (row + 1) % 3, b = (row + 2) % 3;
				const int c = (column + 1) % 3, d = (column + 2) % 3;
				cofactor.At(row, column) = piece.Transform.At(a, c) * piece.Transform.At(b, d) -
										   piece.Transform.At(a, d) * piece.Transform.At(b, c);
				if (mirrored) cofactor.At(row, column) = -cofactor.At(row, column);
			}

		// Each point's influences, joined and summed once.
		std::vector<std::array<uint32_t, 2>> held(points.size(), {0, 0});
		if (!piece.Influences.empty()) {
			std::vector<uint32_t> order(piece.Influences.size());
			for (uint32_t at = 0; at < order.size(); at++)
				order[at] = at;
			std::stable_sort(order.begin(), order.end(), [&piece](uint32_t a, uint32_t b) {
				return piece.Influences[a].Point < piece.Influences[b].Point;
			});
			for (size_t at = 0; at < order.size();) {
				const uint32_t point = piece.Influences[order[at]].Point;
				const uint32_t begin = static_cast<uint32_t>(Held.size());
				for (; at < order.size() && piece.Influences[order[at]].Point == point; at++) {
					const SceneInfluence &influence = piece.Influences[order[at]];
					if (influence.Joint >= Joints.size() || point >= points.size())
						return refuse("a skin weight names a joint or a vertex that is not there");
					if (!(influence.Weight > 0.0f) || !std::isfinite(influence.Weight)) continue;
					Held.push_back(influence);
				}
				if (Held.size() > MAXIMUM_SKIN_WEIGHTS) return refuse(TOO_MANY_SKIN_WEIGHTS);
				held[point] = {begin, static_cast<uint32_t>(Held.size())};
			}
		}

		std::unordered_map<CornerKey, uint32_t, CornerKeyHash> known;
		const uint32_t firstVertex = static_cast<uint32_t>(Vertices.size());
		// The control point behind each vertex this piece adds.
		std::vector<uint32_t> sources;
		std::vector<Three> outline;
		std::vector<std::array<uint32_t, 3>> triangles;
		std::vector<uint32_t> emitted;
		for (size_t face = 0; face < faces; face++) {
			const uint32_t begin = piece.FaceStarts[face];
			const uint32_t end = piece.FaceStarts[face + 1];
			if (end - begin < 3) continue;
			outline.clear();
			for (uint32_t corner = begin; corner < end; corner++)
				outline.push_back(points[piece.CornerPoints[corner]]);
			Three area = AreaVector(outline);
			triangles.clear();
			Triangulate(outline, triangles);
			if (mirrored)
				for (double &value : area)
					value = -value;
			const Three faceNormal = Unit(area, {0.0, 1.0, 0.0});

			emitted.clear();
			for (uint32_t corner = begin; corner < end; corner++) {
				const uint32_t point = piece.CornerPoints[corner];
				Three normal = faceNormal;
				if (haveNormals) {
					const std::array<float, 3> &authored = piece.CornerNormals[corner];
					const Three turned = cofactor.Point(authored[0], authored[1], authored[2]);
					if (std::isfinite(turned[0]) && std::isfinite(turned[1]) && std::isfinite(turned[2]))
						normal = Unit(turned, faceNormal);
				} else if (!isFlat(face)) {
					normal = Unit(creased.empty() ? smooth[point] : creased[corner], faceNormal);
				}
				assets::MeshVertex vertex{};
				for (size_t axis = 0; axis < 3; axis++) {
					vertex.Position[axis] = Plain(points[point][axis]);
					vertex.Normal[axis] = Plain(normal[axis]);
				}
				if (haveTexCoords)
					for (size_t axis = 0; axis < 2; axis++) {
						const float value = piece.CornerTexCoords[corner][axis];
						vertex.TexCoord[axis] = std::isfinite(value) ? Plain(value) : 0.0f;
					}
				const CornerKey key{
					point,
					{std::bit_cast<uint32_t>(vertex.Normal[0]),
					 std::bit_cast<uint32_t>(vertex.Normal[1]),
					 std::bit_cast<uint32_t>(vertex.Normal[2]),
					 std::bit_cast<uint32_t>(vertex.TexCoord[0]),
					 std::bit_cast<uint32_t>(vertex.TexCoord[1])}
				};
				const auto [entry, added] = known.try_emplace(key, static_cast<uint32_t>(Vertices.size()));
				if (added) {
					if (Vertices.size() >= MAXIMUM_IMPORTED_VERTICES)
						return refuse("more vertices than a mesh holds");
					Vertices.push_back(vertex);
					VertexWeights.push_back(held[point]);
					sources.push_back(point);
				}
				emitted.push_back(entry->second);
			}

			const uint32_t slot = face < piece.FaceMaterials.size() ? piece.FaceMaterials[face] : 0;
			const uint32_t material =
				piece.Materials.empty() ? std::numeric_limits<uint32_t>::max()
										: piece.Materials[std::min<size_t>(slot, piece.Materials.size() - 1)];
			std::vector<uint32_t> &indices = RunOf(material).Indices;
			for (const std::array<uint32_t, 3> &triangle : triangles) {
				if (IndexCount + 3 > MAXIMUM_IMPORTED_INDICES)
					return refuse("more triangles than a mesh holds");
				indices.push_back(emitted[triangle[0]]);
				indices.push_back(emitted[mirrored ? triangle[2] : triangle[1]]);
				indices.push_back(emitted[mirrored ? triangle[1] : triangle[2]]);
				IndexCount += 3;
			}
		}

		for (const SceneMorph &morph : piece.Morphs) {
			if (morph.Points.size() != morph.Offsets.size()) return refuse("a shape key is not whole");
			std::vector<Three> shift(points.size(), Three{});
			std::vector<Three> moved = points;
			for (size_t at = 0; at < morph.Points.size(); at++) {
				const uint32_t point = morph.Points[at];
				if (point >= points.size())
					return refuse("shape key '" + morph.Name + "' moves a vertex that is not there");
				const std::array<float, 3> &offset = morph.Offsets[at];
				for (int row = 0; row < 3; row++) {
					const double value = piece.Transform.At(row, 0) * offset[0] +
										 piece.Transform.At(row, 1) * offset[1] +
										 piece.Transform.At(row, 2) * offset[2];
					if (!std::isfinite(static_cast<float>(value)))
						return refuse("shape key '" + morph.Name + "' holds a value that is not finite");
					shift[point][static_cast<size_t>(row)] = value;
					moved[point][static_cast<size_t>(row)] = points[point][static_cast<size_t>(row)] + value;
				}
			}
			const std::vector<Three> turned = smoothOver(moved);
			const std::string name = Clipped(morph.Name, assets::Mesh::MAXIMUM_MORPH_NAME_BYTES);
			auto found = std::find_if(Morphs.begin(), Morphs.end(), [&name](const NamedMorph &candidate) {
				return candidate.Name == name;
			});
			if (found == Morphs.end()) found = Morphs.insert(Morphs.end(), {name, morph.DefaultWeight, {}});
			for (size_t at = 0; at < sources.size(); at++) {
				const uint32_t point = sources[at];
				const Three before = Unit(smooth[point], {0.0, 1.0, 0.0});
				const Three after = Unit(turned[point], before);
				assets::MorphDelta delta;
				delta.Vertex = firstVertex + static_cast<uint32_t>(at);
				bool still = true;
				for (size_t axis = 0; axis < 3; axis++) {
					delta.Position[axis] = Plain(shift[point][axis]);
					const double turn = after[axis] - before[axis];
					delta.Normal[axis] = std::abs(turn) < 1e-6 ? 0.0f : Plain(turn);
					still = still && delta.Position[axis] == 0.0f && delta.Normal[axis] == 0.0f;
				}
				if (!still) found->Deltas.push_back(delta);
			}
		}
		return true;
	}

	bool SceneBuilder::Finish(ImportedModel &model, ImportNote &failure) {
		const auto refuse = [&](std::string reason) {
			failure = {ImportSeverity::Error, {}, std::move(reason)};
			return false;
		};
		if (Vertices.empty() || IndexCount == 0) return refuse("no triangles");
		if (Runs.size() > assets::Mesh::MAXIMUM_SUBMESHES) return refuse("more materials than a mesh holds");

		assets::MeshData mesh;
		mesh.Indices.reserve(IndexCount);
		for (Run &run : Runs) {
			if (run.Indices.empty()) continue;
			assets::Submesh submesh;
			submesh.FirstIndex = static_cast<uint32_t>(mesh.Indices.size());
			submesh.IndexCount = static_cast<uint32_t>(run.Indices.size());
			if (run.Material < model.Materials.size()) {
				const ImportedMaterial &material = model.Materials[run.Material];
				submesh.Material = Clipped(material.Name, assets::Mesh::MAXIMUM_MATERIAL_BYTES);
				submesh.Texture = material.BaseColourMap;
				std::copy(
					std::begin(material.BaseColour),
					std::end(material.BaseColour),
					std::begin(submesh.BaseColour)
				);
			}
			mesh.Indices.insert(mesh.Indices.end(), run.Indices.begin(), run.Indices.end());
			mesh.Submeshes.push_back(std::move(submesh));
		}

		if (!Held.empty()) {
			// Only a joint some vertex is held by, and its ancestors, are worth a
			// palette slot. Past the ceiling the ancestors go too.
			std::vector<uint8_t> keep(Joints.size(), 0);
			for (const SceneInfluence &influence : Held)
				keep[influence.Joint] = 1;
			const auto ancestorOf = [&](size_t joint, bool kept) -> int32_t {
				int32_t walk = Joints[joint].Parent;
				for (size_t steps = 0; steps < Joints.size() && walk >= 0; steps++) {
					if (static_cast<size_t>(walk) >= Joints.size()) return -1;
					if (!kept || keep[static_cast<size_t>(walk)]) return walk;
					walk = Joints[static_cast<size_t>(walk)].Parent;
				}
				return -1;
			};
			std::vector<uint8_t> whole = keep;
			for (size_t joint = 0; joint < Joints.size(); joint++) {
				if (!keep[joint]) continue;
				int32_t walk = Joints[joint].Parent;
				for (size_t steps = 0; steps < Joints.size() && walk >= 0; steps++) {
					if (static_cast<size_t>(walk) >= Joints.size() || whole[static_cast<size_t>(walk)]) break;
					whole[static_cast<size_t>(walk)] = 1;
					walk = Joints[static_cast<size_t>(walk)].Parent;
				}
			}
			if (std::count(whole.begin(), whole.end(), uint8_t{1}) <= assets::Mesh::MAXIMUM_JOINTS) {
				keep = whole;
			} else {
				model.Notes.push_back(
					{ImportSeverity::Warning,
					 {},
					 "the rig is past the joint palette, so joints that hold no "
					 "vertex are left out"}
				);
			}
			const size_t kept = static_cast<size_t>(std::count(keep.begin(), keep.end(), uint8_t{1}));
			if (kept > assets::Mesh::MAXIMUM_JOINTS)
				return refuse(
					std::to_string(kept) + " joints hold vertices and the palette holds " +
					std::to_string(assets::Mesh::MAXIMUM_JOINTS)
				);

			std::vector<uint16_t> slots(Joints.size(), assets::MeshJoint::NO_PARENT);
			std::vector<core::CFrame> rests(Joints.size());
			// Found once: a chain may be far longer than the palette.
			std::vector<int32_t> above(Joints.size(), -1);
			for (size_t joint = 0; joint < Joints.size(); joint++) {
				rests[joint] = FrameOf(Joints[joint].Rest);
				if (keep[joint]) above[joint] = ancestorOf(joint, true);
			}
			while (mesh.Skeleton.size() < kept) {
				const size_t before = mesh.Skeleton.size();
				for (size_t joint = 0; joint < Joints.size(); joint++) {
					if (!keep[joint] || slots[joint] != assets::MeshJoint::NO_PARENT) continue;
					const int32_t parent = above[joint];
					if (parent >= 0 && slots[static_cast<size_t>(parent)] == assets::MeshJoint::NO_PARENT)
						continue;
					slots[joint] = static_cast<uint16_t>(mesh.Skeleton.size());
					assets::MeshJoint entry;
					entry.Name = Clipped(Joints[joint].Name, assets::Mesh::MAXIMUM_MATERIAL_BYTES);
					if (parent >= 0) {
						entry.Parent = slots[static_cast<size_t>(parent)];
						entry.Rest = rests[static_cast<size_t>(parent)].Inverse() * rests[joint];
					} else {
						entry.Rest = rests[joint];
					}
					// The vertices are in the engine's space, so the bind is the
					// joint's own place undone.
					entry.InverseBind = rests[joint].Inverse();
					mesh.Skeleton.push_back(std::move(entry));
				}
				if (mesh.Skeleton.size() == before) return refuse("the joints form a cycle");
			}
			mesh.JointCount = static_cast<uint16_t>(kept);

			for (size_t vertex = 0; vertex < Vertices.size(); vertex++) {
				const auto [begin, end] = VertexWeights[vertex];
				std::vector<JointWeight> influences;
				for (uint32_t at = begin; at < end; at++)
					influences.push_back({slots[Held[at].Joint], Held[at].Weight});
				PackJointWeights(influences, Vertices[vertex]);
			}
		}

		if (Morphs.size() > assets::Mesh::MAXIMUM_MORPH_TARGETS) {
			model.Notes.push_back(
				{ImportSeverity::Warning,
				 {},
				 "the mesh holds " + std::to_string(assets::Mesh::MAXIMUM_MORPH_TARGETS) + " shapes of the " +
					 std::to_string(Morphs.size()) + " in the file"}
			);
			Morphs.resize(assets::Mesh::MAXIMUM_MORPH_TARGETS);
		}
		for (NamedMorph &morph : Morphs)
			if (!morph.Deltas.empty())
				mesh.Morphs.push_back({std::move(morph.Name), morph.DefaultWeight, std::move(morph.Deltas)});

		mesh.Vertices = std::move(Vertices);
		mesh.ComputeBounds();
		if (!mesh.IsValid()) return refuse("the imported mesh is not valid geometry");
		model.Mesh = std::move(mesh);
		return true;
	}
}

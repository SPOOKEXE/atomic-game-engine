#pragma once

// Sixteen kilometres of hills with 131,072 trees, rocks and houses on them, for
// tests and benchmarks of rays over a very large view.
//
//     WideLand land(renderer);
//     view.Instances = land.Rows;
//
// Every kind of thing has thousands of triangles and a texture of its own. The
// numbers are the same on every run and platform.

#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace engine::render::test {
	class WideLand {
	  public:
		static constexpr uint32_t THINGS = 131'072;
		static constexpr float ACROSS = 16'000.0f;

		std::vector<scene::DrawInstance> Rows;
		// The rows before the things: the hills.
		uint32_t FirstThing = 0;

		// @param tiles Pieces of ground along a side, each a mesh of 2,048 triangles.
		explicit WideLand(
			Renderer &render, uint32_t things = THINGS, float across = ACROSS, uint32_t tiles = 16
		) {
			AddGround(render, tiles);
			FirstThing = uint32_t(Rows.size());
			std::array<Kind, KINDS> kinds;
			for (uint32_t index = 0; index < KINDS; ++index)
				kinds[index] = AddKind(render, index);
			for (uint32_t index = 0; index < things; ++index) {
				const Kind &kind = kinds[std::min(uint32_t(Spread() * KINDS), KINDS - 1)];
				// Thicker near the middle, where the eye is.
				const float turn = Spread() * 2.0f * std::numbers::pi_v<float>;
				const float away = 12.0f + std::pow(Spread(), 1.6f) * (across * 0.5f - 20.0f);
				const float x = std::cos(turn) * away, z = std::sin(turn) * away;
				const float size = kind.Size * (0.7f + 0.6f * Spread());
				scene::DrawInstance row;
				row.Source = Rows.size() + 1;
				row.Mesh = kind.Mesh;
				row.Texture = kind.Texture;
				row.HalfExtent = {kind.Half.x * size, kind.Half.y * size, kind.Half.z * size};
				row.Frame = core::CFrame::Angles(0.0f, Spread() * 6.28f, 0.0f);
				row.Frame.Position = {x, Height(x, z) + row.HalfExtent.Y * 0.95f, z};
				row.SpecularFactor = 0.3f;
				Rows.push_back(row);
			}
		}

		static float Height(float x, float z) {
			const float away = std::clamp(std::hypot(x, z) / 1500.0f, 0.0f, 1.0f);
			return away * (45.0f * std::sin(x * 0.0021f) * std::cos(z * 0.0017f) +
						   18.0f * std::sin(x * 0.0063f + z * 0.0048f)) +
				   1.2f * std::sin(x * 0.05f) * std::sin(z * 0.043f);
		}

	  private:
		static constexpr uint32_t KINDS = 24, TILE_CELLS = 32;

		struct Kind {
			core::Name Mesh, Texture;
			glm::vec3 Half{0.5f};
			float Size = 1.0f;
		};

		uint32_t State = 0x9E3779B9u;
		float Spread() {
			State ^= State << 13;
			State ^= State >> 17;
			State ^= State << 5;
			return float(State >> 8) * 0x1p-24f;
		}

		void AddGround(Renderer &render, uint32_t tiles) {
			const core::Name soil("wide.soil");
			AddTexture(render, soil, {112, 124, 70}, 26);
			const float side = ACROSS / float(tiles), step = side / TILE_CELLS;
			for (uint32_t tile = 0; tile < tiles * tiles; ++tile) {
				const float x = (float(tile % tiles) + 0.5f) * side - ACROSS * 0.5f;
				const float z = (float(tile / tiles) + 0.5f) * side - ACROSS * 0.5f;
				assets::MeshData mesh;
				for (uint32_t row = 0; row <= TILE_CELLS; ++row)
					for (uint32_t column = 0; column <= TILE_CELLS; ++column) {
						const float px = (float(column) - TILE_CELLS * 0.5f) * step;
						const float pz = (float(row) - TILE_CELLS * 0.5f) * step;
						const auto at = [&](float dx, float dz) { return Height(x + px + dx, z + pz + dz); };
						const glm::vec3 normal =
							glm::normalize(glm::vec3(at(-1, 0) - at(1, 0), 2.0f, at(0, -1) - at(0, 1)));
						mesh.Vertices.push_back(
							{{px, at(0, 0), pz},
							 {normal.x, normal.y, normal.z},
							 {float(column) * 2.0f, float(row) * 2.0f}}
						);
					}
				for (uint32_t row = 0; row < TILE_CELLS; ++row)
					for (uint32_t column = 0; column < TILE_CELLS; ++column) {
						const uint32_t a = row * (TILE_CELLS + 1) + column, b = a + TILE_CELLS + 1;
						mesh.Indices.insert(mesh.Indices.end(), {a, b, a + 1, a + 1, b, b + 1});
					}
				scene::DrawInstance row;
				row.Source = Rows.size() + 1;
				row.Mesh = core::Name("wide.ground." + std::to_string(tile));
				row.Texture = soil;
				mesh.ComputeBounds();
				Add(render, row.Mesh, mesh);
				const core::Vector3 centre = (mesh.Minimum + mesh.Maximum) * 0.5f;
				row.HalfExtent = (mesh.Maximum - mesh.Minimum) * 0.5f;
				row.Frame.Position = {x + centre.X, centre.Y, z + centre.Z};
				row.SpecularFactor = 0.0f;
				Rows.push_back(row);
			}
		}

		// A lump of `around` by `down` cells, pushed about by waves.
		static void Lump(
			assets::MeshData &out,
			glm::vec3 at,
			glm::vec3 size,
			uint32_t around,
			uint32_t down,
			float rough,
			float seed
		) {
			const uint32_t base = uint32_t(out.Vertices.size());
			for (uint32_t y = 0; y <= down; ++y)
				for (uint32_t x = 0; x <= around; ++x) {
					const float turn = float(x % around) / float(around) * 2.0f * std::numbers::pi_v<float>;
					const float fall = float(y) / float(down) * std::numbers::pi_v<float>;
					const glm::vec3 way(
						std::sin(fall) * std::cos(turn), std::cos(fall), std::sin(fall) * std::sin(turn)
					);
					const float bump =
						1.0f + rough * (std::sin(way.x * 7.0f + seed) * std::sin(way.y * 6.0f) +
										0.5f * std::sin(way.z * 17.0f + seed * 2.0f) *
											std::sin(way.x * 15.0f + way.y * 13.0f));
					const glm::vec3 point = at + way * size * bump;
					const glm::vec3 normal = glm::normalize(way / size);
					out.Vertices.push_back(
						{{point.x, point.y, point.z},
						 {normal.x, normal.y, normal.z},
						 {float(x) / float(around) * 3.0f, float(y) / float(down) * 2.0f}}
					);
				}
			for (uint32_t y = 0; y < down; ++y)
				for (uint32_t x = 0; x < around; ++x) {
					const uint32_t a = base + y * (around + 1) + x, b = a + around + 1;
					out.Indices.insert(out.Indices.end(), {a, a + 1, b, a + 1, b + 1, b});
				}
		}

		// One of the three kinds of thing.
		static assets::MeshData Shape(uint32_t index) {
			const float seed = float(index) * 1.7f;
			assets::MeshData mesh;
			if (index % 3 == 0) {
				// A rock.
				Lump(mesh, {0, 0, 0}, {1.0f, 0.7f, 0.8f}, 64, 40, 0.12f, seed);
			} else if (index % 3 == 1) {
				// A tree: a trunk under five lumps of leaves.
				Lump(mesh, {0, 1.2f, 0}, {0.16f, 1.6f, 0.16f}, 12, 12, 0.05f, seed);
				for (int lump = 0; lump < 5; ++lump) {
					const float turn = float(lump) * 1.257f + seed;
					Lump(
						mesh,
						{std::cos(turn) * 0.8f, 3.1f + 0.35f * float(lump), std::sin(turn) * 0.8f},
						glm::vec3(1.1f, 0.8f, 1.1f),
						40,
						24,
						0.16f,
						seed + float(lump)
					);
				}
			} else {
				// A tower with a dome.
				Lump(mesh, {0, 3.0f, 0}, {1.4f, 5.0f, 1.4f}, 32, 32, 0.03f, seed);
				Lump(mesh, {0, 7.4f, 0}, {1.7f, 1.4f, 1.7f}, 48, 32, 0.0f, seed);
			}
			mesh.ComputeBounds();
			return mesh;
		}

		Kind AddKind(Renderer &render, uint32_t index) {
			Kind kind;
			const std::string name = "wide.kind." + std::to_string(index);
			kind.Mesh = core::Name(name);
			kind.Texture = core::Name(name + ".skin");
			kind.Size = index % 3 == 0 ? 1.6f : index % 3 == 1 ? 1.5f : 1.3f;
			const uint8_t step = uint8_t(index);
			if (index % 3 == 0)
				AddTexture(render, kind.Texture, {120, 116, 110}, 60);
			else if (index % 3 == 1)
				AddTexture(render, kind.Texture, {uint8_t(50 + step * 3), 110, uint8_t(30 + step)}, 70);
			else
				AddTexture(render, kind.Texture, {190, uint8_t(120 + step * 4), 110}, 50);
			const assets::MeshData mesh = Shape(index);
			const core::Vector3 half = (mesh.Maximum - mesh.Minimum) * 0.5f;
			kind.Half = {half.X, half.Y, half.Z};
			Add(render, kind.Mesh, mesh);
			return kind;
		}

		static void Add(Renderer &render, core::Name name, const assets::MeshData &mesh) {
			if (!render.AddMesh(name, mesh)) throw std::runtime_error(std::string(name.Text()));
		}

		// Blotches of a colour, so a ray that reads one texel is not sure of the whole.
		void AddTexture(Renderer &render, core::Name name, std::array<uint8_t, 3> colour, int apart) {
			assets::TextureData skin;
			skin.Width = skin.Height = 128;
			skin.Format = assets::TextureFormat::RGBA8;
			skin.Pixels.resize(size_t(skin.Width) * skin.Height * 4);
			for (uint32_t texel = 0; texel < skin.Width * skin.Height; ++texel) {
				const uint32_t x = texel % 128, y = texel / 128;
				const bool dark = ((x / 16 + y / 16) & 1) != 0;
				const int by = int(float(apart) * (Spread() - 0.5f)) + (dark ? -apart / 2 : apart / 2);
				for (size_t channel = 0; channel < 3; ++channel)
					skin.Pixels[texel * 4 + channel] =
						std::byte(std::clamp(int(colour[channel]) + by, 0, 255));
				skin.Pixels[texel * 4 + 3] = std::byte{255};
			}
			if (!render.AddTexture(name, skin)) throw std::runtime_error(std::string(name.Text()));
		}
	};
}

#pragma once

// The choices of a shell-and-fin surface: what its pieces are, and the noise that says where.
//
// The names are of the forms and not of any use. A `Tuft` is grass, fur or bristles, a `Scale`
// is a shingle, a feather or a dead leaf, a `Dome` is moss, a pebble or a stud.
//
// Each is declared here alone. The words of the text, the lists of the editor and the members
// of `Enum.ShellShape` in a script come from `Describe`, and `ShaderAssembly`'s test holds the
// numbers in `engine-scatter-stack.glsl` to it. A new member goes at the end.
//
// @tier L7 · shared

#include <cstdint>
#include <string_view>

namespace engine::scene {
	enum class ShellShape : uint8_t {
		// Blades from one root.
		Tuft,
		// Leaves in rings about a middle.
		Ring,
		// Petals about a heart, on a stalk.
		Bloom,
		// A cap on a stem. With no stem to see it is a cone.
		Cap,
		// A lump that lies on the ground.
		Dome,
		// One leaf that lies over the next.
		Scale,
		// A block of cells somebody drew or coded; see `CellMask.hpp`.
		Custom,
		// Blocks of cells that are made already. `StockMask` has them.
		//@{
		Box,
		Star,
		Heart,
		Crystal,
		Hoop,
		//@}
	};

	enum class ShellNoise : uint8_t { Smooth, Ridges, Cells, Spots, Everywhere };

	// How a biome's own noise joins the weight of the biome it lies in.
	enum class ShellMix : uint8_t { Inside, Outside, Joined };

	// The name of a member, or nothing past the last.
	//@{
	constexpr std::string_view Describe(ShellShape shape) {
		switch (shape) {
		case ShellShape::Tuft:
			return "Tuft";
		case ShellShape::Ring:
			return "Ring";
		case ShellShape::Bloom:
			return "Bloom";
		case ShellShape::Cap:
			return "Cap";
		case ShellShape::Dome:
			return "Dome";
		case ShellShape::Scale:
			return "Scale";
		case ShellShape::Custom:
			return "Custom";
		case ShellShape::Box:
			return "Box";
		case ShellShape::Star:
			return "Star";
		case ShellShape::Heart:
			return "Heart";
		case ShellShape::Crystal:
			return "Crystal";
		case ShellShape::Hoop:
			return "Hoop";
		}
		return {};
	}
	constexpr std::string_view Describe(ShellNoise noise) {
		switch (noise) {
		case ShellNoise::Smooth:
			return "Smooth";
		case ShellNoise::Ridges:
			return "Ridges";
		case ShellNoise::Cells:
			return "Cells";
		case ShellNoise::Spots:
			return "Spots";
		case ShellNoise::Everywhere:
			return "Everywhere";
		}
		return {};
	}
	constexpr std::string_view Describe(ShellMix mix) {
		switch (mix) {
		case ShellMix::Inside:
			return "Inside";
		case ShellMix::Outside:
			return "Outside";
		case ShellMix::Joined:
			return "Joined";
		}
		return {};
	}
	//@}
}

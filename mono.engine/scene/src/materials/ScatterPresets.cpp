// The stacks an editor and a script can start from. Each is made to be put into another one
// too, so its sizes are those of things a hand wide on a `size` of one metre.

#include <engine/scene/materials/ScatterStyle.hpp>

#include <algorithm>

namespace engine::scene {
	namespace {
		// clang-format off
		constexpr ScatterPreset SCATTER_PRESETS[] = {
			{"Lawn",
			 "scatter:layers=32"
			 "|biome=Lawn;noise=Everywhere;ground=0.05,0.09,0.02;groundAmount=0.9"
			 "|biome=Worn;in=Lawn;size=1.6;cover=0.3;edge=0.8;tall=0.55;tint=1.3,1.15,0.7"
			 "|piece=Blades;in=Lawn;shape=Tuft;spacing=0.09;height=0.8;count=7;leaf=0.5;lean=0.25;uneven=0.35"
			 "|piece=Short blades;in=Worn;shape=Tuft;spacing=0.09;height=0.8;count=7;leaf=0.5;lean=0.4",
			 1.0f, 0.09f},
			{"Meadow",
			 "scatter:layers=52"
			 "|biome=Meadow;noise=Everywhere;ground=0.05,0.08,0.02;groundAmount=0.9"
			 "|biome=Daisies;in=Meadow;size=1.4;cover=0.45;edge=0.6"
			 "|biome=Poppies;in=Meadow;size=2.2;cover=0.3;edge=0.5;seed=4"
			 "|biome=Clover;in=Meadow;size=0.9;cover=0.3;claim=0.3;seed=9"
			 "|piece=Tall grass;in=Meadow;shape=Tuft;spacing=0.15;height=0.75;count=8;leaf=0.4;lean=0.5"
			 "|piece=Daisy;in=Daisies;shape=Bloom;spacing=0.14;density=0.8;width=0.6;height=0.95;count=13;rows=1;"
			 "leaf=0.32;point=0.1;cup=0.2;stem=0.1;head=0.14;root=0.75,0.72,0.6;tip=0.9,0.88,0.82;heart=0.85,0.5,0.03;"
			 "spots=0.15;vary=0.15"
			 "|piece=Poppy;in=Poppies;shape=Bloom;spacing=0.2;density=0.8;width=0.7;height=1;count=5;rows=2;leaf=1.1;"
			 "point=0;cup=0.9;stem=0.08;head=0.22;root=0.1,0.01,0.01;tip=0.8,0.05,0.02;heart=0.02,0.02,0.02;spots=0.2"
			 "|piece=Clover leaves;in=Clover;shape=Ring;spacing=0.09;height=0.4;count=3;rows=1;leaf=0.95;point=0;"
			 "cup=0.4;tip=0.2,0.42,0.08;spots=0.3",
			 1.0f, 0.24f},
			{"Mushroom glade",
			 "scatter:layers=56"
			 "|biome=Glade;noise=Everywhere;ground=0.035,0.07,0.015;groundAmount=0.95"
			 "|biome=Grass;in=Glade;size=0.7;cover=0.62;edge=0.35;seed=11"
			 "|biome=Broadleaf;in=Glade;size=0.8;cover=0.6;edge=0.2;claim=0.3"
			 "|biome=Clover;in=Glade;size=0.6;cover=0.65;edge=0.5;claim=0.15;seed=3"
			 "|biome=Mushroom ring;in=Glade;size=0.8;cover=0.7;edge=0.4;seed=7"
			 "|piece=Short grass;in=Glade;shape=Tuft;spacing=0.15;height=0.34;count=6;leaf=0.6;lean=0.8;uneven=0.5;"
			 "root=0.012,0.045,0.008;tip=0.13,0.3,0.05"
			 "|piece=Tufts;in=Grass;shape=Tuft;spacing=0.3;height=0.95;count=11;leaf=0.6;lean=1;uneven=0.5;"
			 "root=0.012,0.05,0.01;tip=0.26,0.46,0.08"
			 "|piece=Rosette;in=Broadleaf;shape=Ring;spacing=0.6;density=1;width=1;height=0.7;count=5;rows=2;"
			 "leaf=0.54;point=0.3;cup=0;spots=0.4;root=0.015,0.07,0.012;tip=0.2,0.42,0.05;shine=0.15;uneven=0.35"
			 "|piece=Little leaves;in=Clover;shape=Ring;spacing=0.15;height=0.4;count=4;rows=1;leaf=0.95;point=0.05;"
			 "cup=0.2;tip=0.2,0.42,0.06;root=0.03,0.1,0.015;spots=0.3"
			 "|piece=Mushroom;in=Mushroom ring;shape=Cap;spacing=0.36;density=0.55;width=0.8;height=1;uneven=0.7;"
			 "point=0.95;stem=0.24;head=0.38;spots=0.35;root=0.1,0.02,0.2;tip=0.3,0.08,0.42;heart=0.62,0.38,0.7;"
			 "stalk=0.5,0.4,0.42;shine=0.4;lean=0.4",
			 1.0f, 0.3f},
			{"Leaf dome",
			 "scatter:layers=40;shade=0.8;fins=1"
			 "|biome=Dome;noise=Everywhere;ground=0.05,0.12,0.012;groundAmount=1"
			 "|piece=Scales;in=Dome;shape=Scale;spacing=0.19;rows=4;height=1;width=1;leaf=0.7;point=0.8;cup=0.5;lean=0.25;"
			 "uneven=0.25;spots=0.4;root=0.03,0.1,0.01;tip=0.32,0.52,0.06;shine=0.2;vary=0.25",
			 1.0f, 0.13f},
			{"Mossy stone",
			 "scatter:layers=20;shade=0.5"
			 "|biome=Moss;size=0.7;detail=5;cover=0.6;edge=0.7;facing=0.35;warp=0.3;ground=0.05,0.075,0.018;"
			 "groundAmount=0.9"
			 "|biome=Cushions;in=Moss;size=0.35;cover=0.5;edge=0.6;seed=5"
			 "|piece=Moss blades;in=Moss;shape=Tuft;spacing=0.03;height=0.5;count=5;leaf=1.1;lean=0.4;"
			 "root=0.05,0.075,0.018;tip=0.13,0.19,0.04"
			 "|piece=Cushion;in=Cushions;shape=Dome;spacing=0.07;width=1;height=0.45;spots=1;uneven=0.6;"
			 "root=0.045,0.07,0.015;tip=0.12,0.18,0.035",
			 1.0f, 0.035f},
			{"Flower bed",
			 "scatter:layers=52"
			 "|biome=Bed;noise=Everywhere;ground=0.045,0.03,0.02;groundAmount=0.9"
			 "|biome=Red;in=Bed;noise=Cells;size=0.7;cover=0.34"
			 "|biome=White;in=Bed;noise=Cells;size=0.7;cover=0.34;seed=2"
			 "|piece=Foliage;in=Bed;shape=Ring;spacing=0.15;height=0.6;width=1;uneven=0.3;count=6;rows=2;leaf=0.7;point=0.5;cup=0.1;"
			 "root=0.015,0.06,0.012;tip=0.12,0.3,0.05"
			 "|piece=Under leaves;in=Bed;shape=Ring;spacing=0.13;height=0.42;width=1;uneven=0.3;count=5;rows=1;leaf=0.9;"
			 "point=0.4;cup=0;root=0.012,0.05,0.01;tip=0.08,0.22,0.04"
			 "|piece=Violet;in=Bed;shape=Bloom;spacing=0.17;density=0.45;width=0.9;height=0.85;count=5;rows=1;leaf=0.95;"
			 "point=0;cup=0.3;stem=0.1;head=0.2;root=0.6,0.45,0.1;tip=0.24,0.08,0.5"
			 "|piece=Rose;in=Red;shape=Bloom;spacing=0.19;density=0.9;width=0.95;height=1;count=5;rows=4;leaf=1;point=0.1;"
			 "cup=0.7;stem=0.1;head=0.34;root=0.25,0.01,0.02;tip=0.7,0.05,0.07;heart=0.4,0.02,0.03"
			 "|piece=Star;in=White;shape=Bloom;spacing=0.17;density=0.9;width=0.95;height=0.95;count=6;rows=2;leaf=0.45;"
			 "point=0.8;cup=0.3;stem=0.1;head=0.25;root=0.6,0.62,0.4;tip=0.88,0.88,0.84",
			 1.0f, 0.26f},
			{"Forest floor",
			 "scatter:layers=48"
			 "|biome=Litter;noise=Everywhere;ground=0.06,0.035,0.018;groundAmount=0.95"
			 "|biome=Moss;in=Litter;size=1.1;detail=3;cover=0.45;edge=0.5;ground=0.05,0.08,0.015;groundAmount=0.95;claim=0.8"
			 "|biome=Ferns;in=Litter;size=1.6;cover=0.4;edge=0.5;seed=6"
			 "|piece=Dead leaves;in=Litter;shape=Scale;spacing=0.11;density=0.8;height=0.14;leaf=0.6;point=0.5;lean=1;"
			 "root=0.1,0.045,0.015;tip=0.3,0.15,0.05;vary=0.8"
			 "|piece=Moss blades;in=Moss;shape=Tuft;spacing=0.05;height=0.16;count=6;leaf=0.7;tip=0.18,0.27,0.04"
			 "|piece=Fern;in=Ferns;shape=Ring;spacing=0.5;density=0.7;height=0.9;count=9;rows=2;leaf=0.26;point=0.9;"
			 "cup=0.15;spots=0.9;tip=0.16,0.36,0.06"
			 "|piece=Toadstool;in=Moss;shape=Cap;spacing=0.24;density=0.35;width=0.5;height=0.5;point=0.2;"
			 "root=0.3,0.02,0.01;tip=0.55,0.04,0.02;heart=0.85,0.8,0.7;stalk=0.7,0.65,0.55;spots=0.9",
			 1.0f, 0.28f},
			{"Blossom",
			 "scatter:layers=32"
			 "|biome=Blossom;size=0.6;cover=0.7;edge=0.8"
			 "|piece=Bloom;in=Blossom;shape=Bloom;spacing=0.12;density=0.9;width=1;height=0.9;count=5;rows=2;leaf=0.85;"
			 "point=0.1;cup=0.5;stem=0;head=0.9;uneven=0.45;lean=0.6;root=0.5,0.12,0.2;tip=0.9,0.62,0.7;"
			 "heart=0.8,0.5,0.05",
			 1.0f, 0.08f},
			{"Pebbles",
			 "scatter:layers=32;shade=0.9;fins=0.8"
			 "|biome=Shore;noise=Everywhere;ground=0.1,0.08,0.055;groundAmount=1"
			 "|biome=Washed;in=Shore;size=1.2;cover=0.5;edge=0.4;claim=0.6;tint=1.35,1.3,1.2"
			 "|piece=Cobbles;in=Shore;shape=Dome;spacing=0.3;density=0.6;width=1;height=1;uneven=0.6;spots=0.15;"
			 "root=0.07,0.065,0.06;tip=0.26,0.25,0.23;vary=0.9;shine=0.35"
			 "|piece=Pebbles;in=Shore;shape=Dome;spacing=0.13;density=0.95;width=1;height=0.5;uneven=0.6;spots=0.1;"
			 "root=0.09,0.07,0.055;tip=0.36,0.29,0.22;vary=1;shine=0.4"
			 "|piece=Grit;in=Washed;shape=Dome;spacing=0.055;width=1;height=0.2;uneven=0.7;spots=0.2;"
			 "root=0.12,0.1,0.075;tip=0.42,0.36,0.27;vary=1",
			 1.0f, 0.12f},
			{"Dragon scales",
			 "scatter:layers=32;shade=0.95;fins=1"
			 "|biome=Hide;noise=Everywhere;ground=0.02,0.012,0.01;groundAmount=1"
			 "|biome=Old hide;in=Hide;size=1.5;cover=0.4;edge=0.9;tint=1.5,0.75,0.5"
			 "|piece=Scales;in=Hide;shape=Scale;spacing=0.16;rows=3;height=1;width=1;leaf=1;point=0.55;cup=0.35;"
			 "scatter=0.1;lean=0.05;uneven=0.1;spots=0.25;root=0.02,0.03,0.025;tip=0.1,0.24,0.17;vary=0.35;shine=0.75",
			 1.0f, 0.09f},
			{"Spikes",
			 "scatter:layers=64;layerCurve=-0.3;shade=0.8;fins=1"
			 "|biome=Skin;noise=Everywhere;ground=0.06,0.012,0.09;groundAmount=1"
			 "|piece=Spikes;in=Skin;shape=Cap;spacing=0.17;scatter=0.5;width=0.85;height=1;uneven=0.35;lean=0.15;"
			 "point=1;stem=0;head=1;spots=0;root=0.09,0.015,0.14;tip=0.6,0.25,0.75;vary=0.2;shine=0.55"
			 "|piece=Studs;in=Skin;shape=Dome;spacing=0.09;width=0.9;height=0.12;spots=0;root=0.06,0.012,0.09;"
			 "tip=0.2,0.05,0.28;shine=0.5",
			 1.0f, 0.3f},
			{"Feathers",
			 "scatter:layers=32;shade=0.6;fins=1"
			 "|biome=Down;noise=Everywhere;ground=0.2,0.16,0.12;groundAmount=1"
			 "|biome=Barred;in=Down;noise=Ridges;size=0.8;cover=0.35;edge=0.3;tint=0.35,0.3,0.28"
			 "|piece=Feathers;in=Down;shape=Scale;spacing=0.2;rows=4;height=1;width=1;leaf=0.5;point=0.25;cup=0.1;"
			 "scatter=0.45;lean=0.15;uneven=0.25;spots=0.9;root=0.16,0.11,0.07;tip=0.62,0.5,0.36;vary=0.35;shine=0.15",
			 1.0f, 0.07f},
			{"Geode",
			 "scatter:layers=64;shade=0.9;fins=1"
			 "|biome=Rock;noise=Everywhere;ground=0.03,0.02,0.05;groundAmount=1"
			 "|biome=Large;in=Rock;size=0.6;cover=0.45;edge=0.6"
			 "|piece=Crystals;in=Large;shape=Crystal;spacing=0.15;width=1;height=1;uneven=0.7;lean=0.5;scatter=1;"
			 "root=0.05,0.02,0.16;tip=0.5,0.3,0.9;vary=0.5;shine=0.95"
			 "|piece=Middling crystals;in=Rock;shape=Crystal;spacing=0.09;width=1;height=0.5;uneven=0.7;lean=0.6;scatter=1;"
			 "root=0.04,0.02,0.12;tip=0.36,0.2,0.7;vary=0.5;shine=0.95"
			 "|piece=Small crystals;in=Rock;shape=Crystal;spacing=0.045;width=1;height=0.24;uneven=0.6;lean=0.6;scatter=1;"
			 "root=0.03,0.015,0.1;tip=0.24,0.12,0.5;vary=0.5;shine=0.95",
			 1.0f, 0.22f},
			{"Confetti",
			 "scatter:layers=24;shade=0.5"
			 "|piece=Stars;shape=Star;spacing=0.2;density=0.5;height=0.7;uneven=0.4;root=0.6,0.35,0.02;tip=0.95,0.7,0.08;"
			 "shine=0.6"
			 "|piece=Hearts;shape=Heart;spacing=0.18;density=0.45;height=1;uneven=0.4;root=0.4,0.01,0.04;"
			 "tip=0.85,0.06,0.14;shine=0.6"
			 "|piece=Hoops;shape=Hoop;spacing=0.16;density=0.45;height=0.5;uneven=0.4;root=0.02,0.2,0.35;"
			 "tip=0.08,0.5,0.8;shine=0.6",
			 1.0f, 0.06f},
		};
		// clang-format on
	}

	std::span<const ScatterPreset> ScatterPresets() {
		return SCATTER_PRESETS;
	}

	const ScatterPreset *FindScatterPreset(std::string_view name) {
		const auto found = std::ranges::find(SCATTER_PRESETS, name, &ScatterPreset::Name);
		return found == std::end(SCATTER_PRESETS) ? nullptr : &*found;
	}
}

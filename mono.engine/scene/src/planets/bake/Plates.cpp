// See `Plates.hpp`.
//
// Every plate keeps its crust in a frame of its own, by the places of one spread, so that
// drifting blurs nothing. What lies at a place of the ball is found by turning the place
// back into each plate's frame. Where two plates have crust there they meet, and where none
// has they part.
//
// Lengths are those of Earth and times are million years. Numbers marked (C) are from the
// table of Cortial and others.

#include "Plates.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace engine::scene::bake {
	namespace {
		constexpr double PI = std::numbers::pi;
		// Million years a step (C).
		constexpr double STEP = 2.0;
		// The fastest plate (C), 100 mm a year, as an angle in a million years.
		constexpr double FASTEST = 100.0 / EARTH;
		// How far from a front a plate that dives lifts the one over it, and where most.
		constexpr double DIVE_REACH = 950.0, DIVE_MOST = 180.0;
		// Metres it lifts in a million years at full speed, before what lies on it counts.
		constexpr double DIVE_LIFT = 1'600.0;
		// Heights the crust stays between (C), in metres.
		constexpr double DEEPEST = -10'000.0, TALLEST = 10'000.0;
		// Kilometres one continent goes under another before both stick (C).
		constexpr double STICK = 300.0;
		constexpr double GOLDEN = 2.399963229728653;

		using Turn = std::array<Vec, 3>;
		// `turn` after a further turn about an axis.
		Turn Turned(const Turn &turn, const Vec &axis, double angle) {
			const double sine = std::sin(angle), cosine = std::cos(angle);
			Turn out;
			for (size_t column = 0; column < 3; ++column) {
				const Vec &of = turn[column];
				out[column] = of * cosine + Cross(axis, of) * sine + axis * (Dot(axis, of) * (1.0 - cosine));
			}
			return out;
		}
		Vec Out(const Turn &turn, const Vec &at) {
			return turn[0] * at.X + turn[1] * at.Y + turn[2] * at.Z;
		}
		Vec Back(const Turn &turn, const Vec &way) {
			return {Dot(turn[0], way), Dot(turn[1], way), Dot(turn[2], way)};
		}

		// Crust as a plate carries it.
		struct Piece {
			// Metres over what the floor of a sea of its age has, or over the sea for a continent.
			float Lifted = 0.0f;
			float Age = 0.0f, Rested = 1.0e4f, Folded = 0.0f;
			std::array<float, 3> Fold{};
			bool Land = false;
		};

		// Metres of a sea's floor that is this old: it sinks as it cools.
		double FloorOf(double age) {
			return -2'500.0 - 3'300.0 * (1.0 - std::exp(-age / 62.0));
		}
		double HeightOf(const Piece &piece) {
			return piece.Land ? double(piece.Lifted) : FloorOf(double(piece.Age)) + double(piece.Lifted);
		}

		struct Plate {
			Turn Frame{Vec{1.0, 0.0, 0.0}, Vec{0.0, 1.0, 0.0}, Vec{0.0, 0.0, 1.0}};
			// The axis it turns about, as long as its angle in a million years.
			Vec Spin;
			// By place in its frame: which piece lies there, or -1.
			std::vector<int32_t> Slots;
			std::vector<int32_t> Places;
			std::vector<Piece> Pieces;
			// A cap of its frame that all of its crust lies in: the middle, and the least dot with it.
			Vec Middle;
			double Reach = 1.0;

			void Bound(const Spread &spread) {
				Vec sum;
				for (const int32_t place : Places)
					sum += spread.At[size_t(place)];
				Middle = Unit(sum);
				double least = 1.0;
				for (const int32_t place : Places)
					least = std::min(least, Dot(Middle, spread.At[size_t(place)]));
				Reach = std::cos(std::min(std::acos(std::max(least, -1.0)) + 1.5 * spread.Apart, PI));
			}
			void Put(int32_t place, const Piece &piece) {
				int32_t &slot = Slots[size_t(place)];
				if (slot >= 0) {
					Pieces[size_t(slot)] = piece;
					return;
				}
				slot = int32_t(Pieces.size());
				Places.push_back(place);
				Pieces.push_back(piece);
			}
			void Drop(int32_t place) {
				const int32_t slot = Slots[size_t(place)];
				if (slot < 0) return;
				const int32_t last = Places.back();
				Places[size_t(slot)] = last;
				Pieces[size_t(slot)] = Pieces.back();
				Slots[size_t(last)] = slot;
				Slots[size_t(place)] = -1;
				Places.pop_back();
				Pieces.pop_back();
			}
			Vec SpeedAt(const Vec &way) const {
				return Cross(Spin, way);
			}
		};

		// Which plates have crust at a place of the ball, the one on top first.
		struct Cover {
			std::array<int8_t, 3> Plates{-1, -1, -1};
			std::array<int32_t, 3> Slots{-1, -1, -1};
		};

		class Drift {
		  public:
			Drift(const TerrainPlanet &planet, const Spread &spread)
				: Numbers(planet), Places(spread), Count(spread.At.size()),
				  Seed(detail::Mix(uint64_t(planet.Seed) + 0x91e10da5c79e7b1dull)) {}

			void Begin() {
				Covers.resize(Count);
				Source.resize(Count);
				Away.resize(Count);
				const auto plates = size_t(Numbers.Plates);
				std::vector<Vec> middles;
				for (size_t plate = 0; plate < plates; ++plate) {
					// Spread, and then moved about.
					const double z = 1.0 - (2.0 * double(plate) + 1.0) / double(plates);
					const double ring = std::sqrt(1.0 - z * z),
								 turn = GOLDEN * double(plate) + Chance() * 6.0;
					const Vec way{ring * std::cos(turn), z, ring * std::sin(turn)};
					const double loose = 1.1 / std::sqrt(double(plates));
					middles.push_back(Unit(way + Anywhere() * loose));
				}
				const std::vector<uint8_t> owners = Split(middles, Seed + 1);

				// Where continents are: more of the ball than is to be land, for their edges lie
				// under water, and where they push into each other there is less of them after.
				std::vector<float> high(Count);
				Each(Count, 512, [&](size_t at) {
					const Vec &way = Places.At[at];
					high[at] =
						float(Hills(Seed + 2, way, 7'200.0, 2) + 0.4 * Hills(Seed + 3, way, 2'600.0, 4));
				});
				std::vector<float> sorted = high;
				const double asked = double(Numbers.LandShare);
				const double share = std::min(1.6 * asked, asked + 0.6 * (1.0 - asked));
				const auto least = std::min(size_t((1.0 - share) * double(Count)), Count - 1);
				std::ranges::nth_element(sorted, sorted.begin() + ptrdiff_t(least));
				const float shore = Numbers.LandShare <= 0.0f ? 1.0e9f : sorted[least];

				for (size_t plate = 0; plate < plates; ++plate)
					AddPlate(AnySpin());
				for (size_t at = 0; at < Count; ++at) {
					const Vec &way = Places.At[at];
					Piece piece;
					piece.Land = high[at] >= shore;
					if (piece.Land) {
						// Old worn chains from before, and level land between them.
						const double old = Crests(Seed + 4, way, 4'000.0, 2);
						piece.Lifted = float(260.0 + 240.0 * Hills(Seed + 5, way, 1'500.0, 3) + 700.0 * old);
						piece.Rested = 260.0f;
						piece.Folded = float(Step(0.25, 0.7, old) * 0.4);
						const Vec fold = Unit(Cross(way, Swirl(way)));
						piece.Fold = {float(fold.X), float(fold.Y), float(fold.Z)};
					} else
						piece.Age = float(70.0 + 60.0 * Hills(Seed + 6, way, 5'000.0, 2));
					Held[owners[at]].Put(int32_t(at), piece);
				}
				for (size_t spot = 0; spot < Spots.size(); ++spot)
					Spots[spot] = Anywhere();
			}

			void Advance() {
				for (Plate &plate : Held)
					plate.Frame = Turned(plate.Frame, Unit(plate.Spin), Length(plate.Spin) * STEP);
				LookUp();
				FindFronts();
				Dive();
				Collide();
				Part();
				Wear();
				if (Numbers.LandShare > 0.0f) Break();
				Time += STEP;
			}

			std::vector<Crust> End() {
				LookUp();
				FindFronts();
				std::vector<Crust> crust(Count);
				Each(Count, 512, [&](size_t at) {
					const Cover &cover = Covers[at];
					Crust &out = crust[at];
					if (cover.Plates[0] < 0) {
						out.Height = float(FloorOf(0.0));
						return;
					}
					const Plate &plate = Held[size_t(cover.Plates[0])];
					const Piece &piece = plate.Pieces[size_t(cover.Slots[0])];
					out.Height = float(HeightOf(piece));
					out.Lifted = piece.Lifted;
					out.Age = piece.Age, out.Rested = piece.Rested, out.Folded = piece.Folded;
					const Vec fold = Out(plate.Frame, {piece.Fold[0], piece.Fold[1], piece.Fold[2]});
					out.Fold = {float(fold.X), float(fold.Y), float(fold.Z)};
					out.Plate = uint8_t(cover.Plates[0]);
					out.Land = piece.Land;
				});
				Trenches(crust);
				Shores(crust);
				return crust;
			}

		  private:
			// 0 to 1, another each time.
			double Chance() {
				return 0.5 + 0.5 * detail::Part(detail::Mix(Seed + 0x632be59bd9b4e019ull * ++Drawn), 7);
			}
			Vec Anywhere() {
				const double z = 2.0 * Chance() - 1.0, turn = 2.0 * PI * Chance();
				const double ring = std::sqrt(std::max(1.0 - z * z, 0.0));
				return {ring * std::cos(turn), z, ring * std::sin(turn)};
			}
			Vec AnySpin() {
				return Anywhere() * (FASTEST * (0.25 + 0.55 * Chance()));
			}
			// A way that changes slowly over the ball.
			Vec Swirl(const Vec &way) const {
				return {
					Hills(Seed + 11, way, 5'000.0, 2),
					Hills(Seed + 12, way, 5'000.0, 2),
					Hills(Seed + 13, way, 5'000.0, 2)
				};
			}
			size_t AddPlate(const Vec &spin) {
				Plate plate;
				plate.Spin = spin;
				plate.Slots.assign(Count, -1);
				Held.push_back(std::move(plate));
				return Held.size() - 1;
			}

			// Which of some middles each place is nearest to, over ragged borders.
			std::vector<uint8_t> Split(const std::vector<Vec> &middles, uint64_t seed) const {
				std::vector<uint8_t> owners(Count);
				Each(Count, 512, [&](size_t at) {
					const Vec &way = Places.At[at];
					const Vec bent = way + Vec{Hills(seed + 21, way, 3'000.0, 5),
											   Hills(seed + 22, way, 3'000.0, 5),
											   Hills(seed + 23, way, 3'000.0, 5)} *
											   0.22;
					double most = -9.0;
					for (size_t middle = 0; middle < middles.size(); ++middle) {
						const double near = Dot(bent, middles[middle]);
						if (near > most) most = near, owners[at] = uint8_t(middle);
					}
				});
				return owners;
			}

			bool IsLand(int8_t plate, int32_t slot) const {
				return Held[size_t(plate)].Pieces[size_t(slot)].Land;
			}
			// Whether crust `a` lies over crust `b` where both are. A continent floats, and of two
			// floors of the sea the older sinks, as it was when the two plates met.
			bool Over(size_t a, int32_t slotA, size_t b, int32_t slotB) const {
				const Piece &one = Held[a].Pieces[size_t(slotA)], &two = Held[b].Pieces[size_t(slotB)];
				if (one.Land != two.Land) return one.Land;
				return Pair(a, b).Over >= 0 ? size_t(Pair(a, b).Over) == a : a < b;
			}

			void LookUp() {
				Settle();
				std::vector<Vec> middles(Held.size());
				Each(Held.size(), 1, [&](size_t plate) {
					Held[plate].Bound(Places);
					middles[plate] = Out(Held[plate].Frame, Held[plate].Middle);
				});
				Each(Count, 256, [&](size_t at) {
					Cover cover;
					size_t held = 0;
					for (size_t plate = 0; plate < Held.size() && held < cover.Plates.size(); ++plate) {
						const Plate &of = Held[plate];
						if (of.Pieces.empty() || Dot(middles[plate], Places.At[at]) < of.Reach) continue;
						const int32_t slot = of.Slots[size_t(Places.Nearest(Back(of.Frame, Places.At[at])))];
						if (slot < 0) continue;
						size_t to = held++;
						for (; to > 0 && Over(plate, slot, size_t(cover.Plates[to - 1]), cover.Slots[to - 1]);
							 --to)
							cover.Plates[to] = cover.Plates[to - 1], cover.Slots[to] = cover.Slots[to - 1];
						cover.Plates[to] = int8_t(plate), cover.Slots[to] = slot;
					}
					Covers[at] = cover;
				});
			}

			// Two plates that met: who lies over whom, and how far they have pushed into each
			// other's continents.
			struct Meeting {
				int8_t Over = -1;
				double Pushed = 0.0;
			};
			Meeting &Pair(size_t a, size_t b) {
				return Meetings[std::min(a, b) * MOST + std::max(a, b)];
			}
			const Meeting &Pair(size_t a, size_t b) const {
				return Meetings[std::min(a, b) * MOST + std::max(a, b)];
			}
			// Decides for plates that have just met which floor sinks: the older on the whole.
			void Settle() {
				std::vector<double> age(Held.size(), 0.0);
				for (size_t plate = 0; plate < Held.size(); ++plate) {
					double sum = 0.0, count = 0.0;
					for (const Piece &piece : Held[plate].Pieces)
						sum += piece.Land ? 0.0 : piece.Age, count += piece.Land ? 0.0 : 1.0;
					age[plate] = count > 0.0 ? sum / count : 0.0;
				}
				for (size_t a = 0; a < Held.size(); ++a)
					for (size_t b = a + 1; b < Held.size(); ++b)
						if (Meeting &meeting = Pair(a, b); meeting.Over < 0)
							meeting.Over = int8_t(age[a] <= age[b] ? a : b);
			}

			// A place at the edge of the plate on top, over one that dives under it.
			struct Front {
				int32_t At = 0;
				int8_t Top = 0, Under = 0;
				// Both of land.
				bool Join = false;
				// 0 to 1, how fast they close, and metres of what goes under.
				double Speed = 0.0, Height = 0.0;
			};

			void FindFronts() {
				Fronts.clear();
				for (size_t at = 0; at < Count; ++at) {
					const Cover &cover = Covers[at];
					if (cover.Plates[1] < 0) continue;
					const int8_t top = cover.Plates[0], under = cover.Plates[1];
					Vec to;
					for (size_t near = 0; near < Spread::NEAR; ++near) {
						const auto beside = size_t(Places.Beside[at][near]);
						if (Covers[beside].Plates[0] == under) to += Places.At[beside] - Places.At[at];
					}
					const double length = Length(to);
					if (length < 1.0e-9) continue;
					const Vec &way = Places.At[at];
					const Vec closing = Held[size_t(top)].SpeedAt(way) - Held[size_t(under)].SpeedAt(way);
					const double speed = Dot(closing, to) / length / FASTEST;
					if (speed < 0.04) continue;
					const bool join = IsLand(top, cover.Slots[0]) && IsLand(under, cover.Slots[1]);
					Fronts.push_back(
						{int32_t(at),
						 top,
						 under,
						 join,
						 std::min(speed, 1.0),
						 HeightOf(Held[size_t(under)].Pieces[size_t(cover.Slots[1])])}
					);
				}
			}

			// Finds for each place the nearest of some sources that `may` reach it, and how far it is.
			//
			// @param sources By number, the place each lies at.
			template <class F>
			void Spill(const std::vector<int32_t> &sources, double kilometres, const F &may) {
				std::ranges::fill(Source, -1);
				std::ranges::fill(Away, 1.0e9f);
				std::vector<int32_t> ring, next;
				for (size_t source = 0; source < sources.size(); ++source) {
					const auto at = size_t(sources[source]);
					if (Source[at] >= 0) continue;
					Source[at] = int32_t(source), Away[at] = 0.0f;
					ring.push_back(int32_t(at));
				}
				// In waves, each from what the last one left, so no order of workers shows.
				while (!ring.empty()) {
					next.clear();
					for (const int32_t at : ring)
						for (size_t near = 0; near < Spread::NEAR; ++near) {
							const auto beside = size_t(Places.Beside[size_t(at)][near]);
							const int32_t source = Source[size_t(at)];
							const auto away = float(
								Length(Places.At[beside] - Places.At[size_t(sources[size_t(source)])]) * EARTH
							);
							if (away >= Away[beside] || double(away) > kilometres || !may(source, beside))
								continue;
							const bool known = Away[beside] < 1.0e9f;
							Away[beside] = away, Source[beside] = source;
							if (!known || Marked[beside] == 0) next.push_back(int32_t(beside));
							Marked[beside] = 1;
						}
					for (const int32_t at : next)
						Marked[size_t(at)] = 0;
					ring.swap(next);
				}
			}

			// Plates that dive lift the edge of the one over them, and are gone when they are deep.
			void Dive() {
				std::vector<int32_t> sources;
				for (const Front &front : Fronts)
					sources.push_back(front.At);
				Marked.assign(Count, 0);
				Spill(sources, DIVE_REACH, [&](int32_t source, size_t at) {
					return Covers[at].Plates[0] == Fronts[size_t(source)].Top;
				});
				// Each piece looks where it lies now, so no two write the same one.
				for (size_t index = 0; index < Held.size(); ++index) {
					Plate &plate = Held[index];
					Each(plate.Pieces.size(), 256, [&](size_t slot) {
						const Vec way = Out(plate.Frame, Places.At[size_t(plate.Places[slot])]);
						const auto at = size_t(Places.Nearest(way));
						if (Source[at] < 0 || Covers[at].Plates[0] != int8_t(index)) return;
						const Front &front = Fronts[size_t(Source[at])];
						if (front.Join) return;
						Lift(plate, plate.Pieces[slot], way, front, double(Away[at]));
					});
				}
				for (size_t index = 0; index < Held.size(); ++index) {
					Plate &plate = Held[index];
					std::vector<uint8_t> isDeep(plate.Pieces.size(), 0);
					Each(plate.Pieces.size(), 256, [&](size_t slot) {
						if (plate.Pieces[slot].Land) return;
						const auto at =
							size_t(Places.Nearest(Out(plate.Frame, Places.At[size_t(plate.Places[slot])])));
						bool deep = Covers[at].Plates[0] >= 0 && Covers[at].Plates[0] != int8_t(index);
						for (size_t near = 0; near < Spread::NEAR && deep; ++near) {
							const int8_t top = Covers[size_t(Places.Beside[at][near])].Plates[0];
							deep = top >= 0 && top != int8_t(index);
						}
						isDeep[slot] = deep ? 1 : 0;
					});
					std::vector<int32_t> gone;
					for (size_t slot = 0; slot < isDeep.size(); ++slot)
						if (isDeep[slot] != 0) gone.push_back(plate.Places[slot]);
					for (const int32_t place : gone)
						plate.Drop(place);
				}
			}

			void Lift(const Plate &plate, Piece &piece, const Vec &way, const Front &front, double away) {
				// Up to the most and slowly down from there.
				const double near = away < DIVE_MOST ? Mix(0.35, 1.0, Step(0.0, DIVE_MOST, away))
													 : std::pow(1.0 - Step(DIVE_MOST, DIVE_REACH, away), 3.0);
				const double tall = std::clamp((front.Height - DEEPEST) / (TALLEST - DEEPEST), 0.0, 1.0);
				double lift = DIVE_LIFT * STEP * front.Speed * near * (0.03 + tall * tall);
				const Vec &from = Places.At[size_t(front.At)];
				if (!piece.Land) {
					// Only a narrow line of fire mountains stands on the floor of a sea, with gaps.
					const double line = std::max(1.0 - std::abs(away - 200.0) / 130.0, 0.0);
					const double fires = Step(-0.25, 0.5, Hills(Seed + 31, from, 900.0, 2));
					lift = lift * 0.25 + 260.0 * STEP * front.Speed * line * line * fires;
				} else {
					// Nor is a chain as high all along.
					lift *= 0.55 + 0.9 * Step(-0.7, 0.8, Hills(Seed + 32, from, 2'200.0, 3));
					const double height = double(piece.Lifted);
					lift *= std::clamp(1.0 - height / 6'500.0, 0.0, 1.0);
				}
				piece.Lifted += float(lift);
				Crease(plate, piece, way, way - from, front, lift / (DIVE_LIFT * STEP * 0.03));
				if (!piece.Land && HeightOf(piece) > 250.0) {
					// An island that grew stays: it is light crust now.
					piece.Lifted = float(HeightOf(piece));
					piece.Land = true;
				}
			}

			// Turns the fold of a piece along the front that presses it.
			void Crease(
				const Plate &plate,
				Piece &piece,
				const Vec &way,
				const Vec &off,
				const Front &front,
				double much
			) {
				if (much < 0.02) return;
				// Athwart the way to the front and the way the plates close, by half of each.
				const Vec closing =
					Held[size_t(front.Under)].SpeedAt(way) - Held[size_t(front.Top)].SpeedAt(way);
				const Vec press = Unit(Level(off, way), Unit(closing)) + Unit(Level(closing, way)) * 0.35;
				Vec along = Back(plate.Frame, Unit(Cross(way, press)));
				const Vec old{piece.Fold[0], piece.Fold[1], piece.Fold[2]};
				if (Dot(old, along) < 0.0) along = along * -1.0;
				const double share = std::clamp(0.3 * much, 0.0, 0.6);
				const Vec fold =
					Unit(old * ((1.0 - share) * std::max(double(piece.Folded), 0.05)) + along * share);
				piece.Fold = {float(fold.X), float(fold.Y), float(fold.Z)};
				piece.Folded = float(std::min(double(piece.Folded) + 0.25 * much, 1.0));
				piece.Rested = float(Mix(double(piece.Rested), 0.0, std::clamp(much, 0.0, 1.0)));
			}

			// Continents that meet push into each other for a while and then stick: the part that
			// went under joins the plate over it, and a broad chain rises along the seam.
			void Collide() {
				std::vector<double> speeds(MOST * MOST, 0.0), counts(MOST * MOST, 0.0);
				for (const Front &front : Fronts)
					if (front.Join) {
						const size_t pair = size_t(std::min(front.Top, front.Under)) * MOST +
											size_t(std::max(front.Top, front.Under));
						speeds[pair] += front.Speed, counts[pair] += 1.0;
					}
				for (size_t pair = 0; pair < Meetings.size(); ++pair) {
					Meeting &meeting = Meetings[pair];
					if (counts[pair] < 1.0) continue;
					meeting.Pushed += speeds[pair] / counts[pair] * FASTEST * STEP * EARTH;
					if (meeting.Pushed < STICK) continue;
					meeting.Pushed = 0.0;
					Join(pair / MOST, pair % MOST);
					// One a step: the covers have changed.
					return;
				}
			}

			void Join(size_t a, size_t b) {
				// The larger keeps its name.
				const size_t over = Held[a].Pieces.size() >= Held[b].Pieces.size() ? a : b;
				const size_t under = over == a ? b : a;
				Plate &top = Held[over], &low = Held[under];
				// What dived is gone since the plates were last looked up.
				LookUp();
				// The seam, and the land of the lower plate that hangs together with it.
				std::vector<int32_t> seam, open;
				std::vector<uint8_t> taken(Count, 0);
				for (size_t at = 0; at < Count; ++at) {
					const Cover &cover = Covers[at];
					int32_t place = -1;
					bool other = false;
					for (size_t layer = 0; layer < 2; ++layer) {
						if (cover.Plates[layer] == int8_t(under) &&
							IsLand(cover.Plates[layer], cover.Slots[layer]))
							place = low.Places[size_t(cover.Slots[layer])];
						other |= cover.Plates[layer] == int8_t(over) &&
								 IsLand(cover.Plates[layer], cover.Slots[layer]);
					}
					if (place < 0 || !other) continue;
					seam.push_back(int32_t(at));
					if (taken[size_t(place)] == 0) taken[size_t(place)] = 1, open.push_back(place);
				}
				if (seam.empty()) return;
				double area = 0.0;
				while (!open.empty()) {
					const int32_t place = open.back();
					open.pop_back();
					area += 1.0;
					for (size_t near = 0; near < Spread::NEAR; ++near) {
						const int32_t beside = Places.Beside[size_t(place)][near];
						const int32_t slot = low.Slots[size_t(beside)];
						if (slot < 0 || taken[size_t(beside)] != 0 || !low.Pieces[size_t(slot)].Land)
							continue;
						taken[size_t(beside)] = 1;
						open.push_back(beside);
					}
				}
				Front press;
				press.Top = int8_t(over), press.Under = int8_t(under);
				const Vec middle = Places.At[size_t(seam[seam.size() / 2])];
				const double speed = Length(low.SpeedAt(middle) - top.SpeedAt(middle)) / FASTEST;

				Move(low, top, taken);
				LookUp();

				// Broad and high where much land came fast.
				const double large = std::sqrt(area / double(Count) * 30.0);
				const double reach = 620.0 * std::clamp(std::sqrt(speed * large), 0.45, 1.25);
				const double lift = 6'300.0 * std::clamp(std::sqrt(speed) * std::sqrt(large), 0.4, 1.15);
				Marked.assign(Count, 0);
				Spill(seam, reach, [&](int32_t, size_t at) {
					return Covers[at].Plates[0] == int8_t(over) && IsLand(int8_t(over), Covers[at].Slots[0]);
				});
				Each(top.Pieces.size(), 256, [&](size_t slot) {
					Piece &piece = top.Pieces[slot];
					const Vec way = Out(top.Frame, Places.At[size_t(top.Places[slot])]);
					const auto at = size_t(Places.Nearest(way));
					if (Source[at] < 0 || !piece.Land) return;
					const Vec &from = Places.At[size_t(seam[size_t(Source[at])])];
					const double part = double(Away[at]) / reach, left = 1.0 - part * part;
					double much =
						left * left * (0.6 + 0.8 * Step(-0.8, 0.9, Hills(Seed + 33, way, 2'000.0, 3)));
					// Land that is high already folds on, but hardly rises.
					much *= std::clamp(1.15 - double(piece.Lifted) / 6'500.0, 0.0, 1.0);
					piece.Lifted += float(lift * much);
					Vec off = way - from;
					if (Length(off) < 0.5 * Places.Apart) off = middle - way;
					Crease(top, piece, way, off, press, 1.6 * much);
				});
				// They go on together, by how much each brings, and more slowly.
				const double weight = area / (area + double(top.Pieces.size()));
				top.Spin = Mixed(top.Spin, low.Spin, weight) * 0.8;
				low.Spin = Mixed(low.Spin, top.Spin, 0.5);
				if (low.Pieces.size() < Count / 400) Fuse(under, over);
			}
			static Vec Mixed(const Vec &from, const Vec &to, double share) {
				return from * (1.0 - share) + to * share;
			}

			// Takes some places of one plate's frame into another plate.
			void Move(Plate &from, Plate &to, const std::vector<uint8_t> &taken) {
				// From the frame that is filled, so that it has no holes after.
				std::vector<int32_t> slots(Count, -1);
				Each(Count, 256, [&](size_t place) {
					const Vec way = Out(to.Frame, Places.At[place]);
					const auto source = size_t(Places.Nearest(Back(from.Frame, way)));
					if (taken[source] != 0) slots[place] = from.Slots[source];
				});
				for (size_t place = 0; place < Count; ++place) {
					if (slots[place] < 0) continue;
					Piece piece = from.Pieces[size_t(slots[place])];
					const Vec fold =
						Back(to.Frame, Out(from.Frame, {piece.Fold[0], piece.Fold[1], piece.Fold[2]}));
					piece.Fold = {float(fold.X), float(fold.Y), float(fold.Z)};
					if (const int32_t held = to.Slots[place]; held >= 0) {
						const Piece &other = to.Pieces[size_t(held)];
						if (other.Land && (!piece.Land || other.Lifted > piece.Lifted)) continue;
					}
					to.Put(int32_t(place), piece);
				}
				for (size_t place = 0; place < Count; ++place)
					if (taken[place] != 0) from.Drop(int32_t(place));
			}
			// Makes one plate a part of another.
			void Fuse(size_t from, size_t to) {
				const std::vector<uint8_t> all(Count, 1);
				Move(Held[from], Held[to], all);
				for (size_t other = 0; other < MOST; ++other)
					if (other != from) Pair(from, other) = {};
			}

			// New floor where no plate is, young at the ridge between those that part.
			void Part() {
				LookUp();
				std::vector<int32_t> sources;
				std::vector<int8_t> owners;
				size_t bare = 0;
				for (size_t at = 0; at < Count; ++at) {
					if (Covers[at].Plates[0] < 0) {
						++bare;
						continue;
					}
					bool edge = false;
					for (size_t near = 0; near < Spread::NEAR; ++near)
						edge |= Covers[size_t(Places.Beside[at][near])].Plates[0] < 0;
					if (!edge) continue;
					sources.push_back(int32_t(at));
					owners.push_back(Covers[at].Plates[0]);
				}
				if (bare == 0 || sources.empty()) return;
				Marked.assign(Count, 0);
				Spill(sources, 2.0 * EARTH, [&](int32_t, size_t at) { return Covers[at].Plates[0] < 0; });
				for (size_t at = 0; at < Count; ++at) {
					if (Covers[at].Plates[0] >= 0 || Source[at] < 0) continue;
					Plate &plate = Held[size_t(owners[size_t(Source[at])])];
					const Vec back = Back(plate.Frame, Places.At[at]);
					const int32_t place = Places.Nearest(back);
					if (plate.Slots[size_t(place)] >= 0) continue;
					Piece piece;
					piece.Age = float(0.5 * STEP);
					// Along the ridge, which its small hills follow.
					const Vec off =
						Level(Places.At[at] - Places.At[size_t(sources[size_t(Source[at])])], Places.At[at]);
					const Vec fold = Back(plate.Frame, Unit(Cross(Places.At[at], off)));
					piece.Fold = {float(fold.X), float(fold.Y), float(fold.Z)};
					piece.Folded = 0.5f;
					plate.Put(place, piece);
				}
			}

			// Time passes over all crust, and the hot spots under it burn through.
			void Wear() {
				for (Plate &plate : Held)
					Each(plate.Pieces.size(), 1'024, [&](size_t slot) {
						Piece &piece = plate.Pieces[slot];
						piece.Rested += float(STEP);
						piece.Age += float(STEP);
						if (piece.Land) {
							// High land wears fast, and old land lies a few hundred metres up.
							const double over = double(piece.Lifted) - 320.0;
							piece.Lifted -= float(over * (over > 0.0 ? STEP / 95.0 : STEP / 90.0));
						} else
							piece.Lifted -= float(double(piece.Lifted) * STEP / 60.0);
						piece.Folded -= float(double(piece.Folded) * STEP / 420.0);
					});
				for (size_t spot = 0; spot < Spots.size(); ++spot) {
					// Each burns for a while and rests for a while.
					if (Hills(Seed + 41 + spot, {Time / 900.0, 0.3, 0.7}, EARTH / 30.0, 1) < -0.15) continue;
					const auto at = size_t(Places.Nearest(Spots[spot]));
					const Cover &cover = Covers[at];
					if (cover.Plates[0] < 0) continue;
					Plate &plate = Held[size_t(cover.Plates[0])];
					Piece &piece = plate.Pieces[size_t(cover.Slots[0])];
					if (!piece.Land) piece.Lifted = std::min(piece.Lifted + 2'900.0f, 6'300.0f);
				}
				// What dives draws its plate after it.
				std::vector<Vec> pulls(Held.size());
				std::vector<double> counts(Held.size(), 0.0);
				for (const Front &front : Fronts) {
					if (front.Join) continue;
					const auto under = size_t(front.Under);
					const Vec middle = Out(Held[under].Frame, Held[under].Middle);
					pulls[under] += Cross(middle, Unit(Level(Places.At[size_t(front.At)] - middle, middle)));
					counts[under] += 1.0;
				}
				for (size_t index = 0; index < Held.size(); ++index) {
					const Vec pull = pulls[index];
					const double count = counts[index];
					Plate &plate = Held[index];
					if (count < 4.0) continue;
					const double share = 0.02 * STEP * std::min(count / 60.0, 1.0);
					plate.Spin = Mixed(plate.Spin, pull * (0.7 * FASTEST / count), share);
					const double fast = Length(plate.Spin) / FASTEST;
					if (fast < 0.12) plate.Spin = Unit(plate.Spin) * (0.12 * FASTEST);
				}
			}

			// Large plates with much land on them break, or all land would end in one heap.
			void Break() {
				const double usual = double(Count) / double(Numbers.Plates);
				for (size_t index = 0; index < Held.size() && Held.size() + 2 < MOST; ++index) {
					Plate &plate = Held[index];
					double land = 0.0;
					for (const Piece &piece : plate.Pieces)
						land += piece.Land ? 1.0 : 0.0;
					const double size = double(plate.Pieces.size());
					if (size < 0.6 * usual) continue;
					const double share = land / size;
					// (C), for about one break a plate of usual size in 120 million years.
					const double rate = STEP / 120.0 * (0.15 + 1.6 * share) * size / usual;
					if (Chance() > rate * std::exp(-rate)) continue;
					Halve(index, 2 + size_t(Chance() * 1.7));
				}
			}
			void Halve(size_t index, size_t parts) {
				std::vector<Vec> middles;
				const std::vector<int32_t> &places = Held[index].Places;
				// Far enough from each other, or a part is a splinter.
				for (int tries = 0; tries < 60 && middles.size() < parts; ++tries) {
					const auto pick = std::min(size_t(Chance() * double(places.size())), places.size() - 1);
					const Vec way = Places.At[size_t(places[pick])];
					bool clear = true;
					for (const Vec &other : middles)
						clear &= Length(way - other) >
								 0.9 * std::sqrt(4.0 * double(places.size()) / double(Count));
					if (clear) middles.push_back(way);
				}
				if (middles.size() < 2) return;
				const std::vector<uint8_t> owners = Split(middles, Seed + 1'000 + Drawn);
				Vec whole;
				for (const Vec &way : middles)
					whole += way;
				whole = Unit(whole);
				const Vec spin = Held[index].Spin;
				std::vector<size_t> made{index};
				for (size_t part = 1; part < middles.size(); ++part) {
					made.push_back(AddPlate(spin));
					Held.back().Frame = Held[index].Frame;
				}
				std::vector<int32_t> moved;
				for (const int32_t place : Held[index].Places)
					if (owners[size_t(place)] != 0) moved.push_back(place);
				for (const int32_t place : moved) {
					Plate &from = Held[index];
					Held[made[owners[size_t(place)]]].Put(
						place, from.Pieces[size_t(from.Slots[size_t(place)])]
					);
					from.Drop(place);
				}
				for (size_t part = 0; part < made.size(); ++part) {
					const Vec way = Unit(Level(middles[part] - whole, middles[part]));
					const Vec apart = Out(Held[made[part]].Frame, Cross(middles[part], way));
					Held[made[part]].Spin = Mixed(spin, apart * (0.5 * FASTEST), 0.75);
				}
			}

			// How the floor is drawn down before a front, on the side of the plate that dives.
			void Trenches(std::vector<Crust> &crust) {
				std::vector<int32_t> sources;
				std::vector<double> speeds;
				for (const Front &front : Fronts)
					if (!front.Join) sources.push_back(front.At), speeds.push_back(front.Speed);
				Marked.assign(Count, 0);
				Spill(sources, 420.0, [&](int32_t source, size_t at) {
					return Covers[at].Plates[0] != Covers[size_t(sources[size_t(source)])].Plates[0];
				});
				for (size_t at = 0; at < Count; ++at)
					if (Source[at] >= 0 && Away[at] > 0.0f && !crust[at].Land)
						crust[at].Trench = float(
							-(1'200.0 + 3'600.0 * std::sqrt(speeds[size_t(Source[at])])) *
							(1.0 - Step(80.0, 260.0, double(Away[at])))
						);
			}

			// How far each place is from where continent and sea floor meet.
			void Shores(std::vector<Crust> &crust) {
				std::vector<int32_t> sources;
				for (size_t at = 0; at < Count; ++at) {
					bool edge = false;
					for (size_t near = 0; near < Spread::NEAR; ++near)
						edge |= crust[size_t(Places.Beside[at][near])].Land != crust[at].Land;
					if (edge) sources.push_back(int32_t(at));
				}
				Marked.assign(Count, 0);
				Spill(sources, 3.0 * EARTH, [](int32_t, size_t) { return true; });
				for (size_t at = 0; at < Count; ++at) {
					const double away =
						Source[at] >= 0 ? double(Away[at]) + 0.5 * Places.Apart * EARTH : 9'000.0;
					crust[at].Inland = float((crust[at].Land ? away : -away) * 0.001);
				}
			}

			static constexpr size_t MOST = 96;
			// arch-waiver ecs-copy: what one bake was asked for, and no store has it.
			const TerrainPlanet &Numbers;
			const Spread &Places;
			size_t Count;
			uint64_t Seed;
			uint64_t Drawn = 0;
			double Time = 0.0;
			std::vector<Plate> Held;
			std::vector<Meeting> Meetings = std::vector<Meeting>(MOST * MOST);
			std::vector<Cover> Covers;
			std::vector<Front> Fronts;
			std::vector<int32_t> Source;
			std::vector<float> Away;
			std::vector<uint8_t> Marked;
			// Where the ground is hot from below, which does not move with the plates.
			std::array<Vec, 11> Spots{};
		};
	}

	Spread::Spread(uint32_t count) {
		At.resize(count);
		Apart = std::sqrt(4.0 * PI / count);
		for (uint32_t index = 0; index < count; ++index) {
			const double z = 1.0 - (2.0 * index + 1.0) / count;
			const double ring = std::sqrt(1.0 - z * z), turn = GOLDEN * index;
			At[index] = {ring * std::cos(turn), z, ring * std::sin(turn)};
		}
		// They go down in height with their number, so whatever is near is within some numbers.
		const auto within = [&](const Vec &way, double reach, auto &&with) {
			const double turn = std::asin(std::clamp(way.Y, -1.0, 1.0));
			const double high = std::sin(std::min(turn + reach, 0.5 * PI));
			const double low = std::sin(std::max(turn - reach, -0.5 * PI));
			const auto first = int64_t(std::floor((1.0 - high) * 0.5 * count - 0.5));
			const auto last = int64_t(std::ceil((1.0 - low) * 0.5 * count - 0.5));
			const double least = 1.0 - 0.5 * reach * reach;
			for (int64_t index = std::max<int64_t>(first, 0); index <= std::min<int64_t>(last, count - 1);
				 ++index)
				if (const double near = Dot(way, At[size_t(index)]); near > least) with(int32_t(index), near);
		};
		Beside.resize(count);
		Each(count, 64, [&](size_t index) {
			std::vector<std::pair<double, int32_t>> found;
			within(At[index], 3.2 * Apart, [&](int32_t other, double near) {
				if (other != int32_t(index)) found.push_back({-near, other});
			});
			std::ranges::sort(found);
			for (size_t at = 0; at < AROUND; ++at)
				Beside[index][at] = found[std::min(at, found.size() - 1)].second;
		});
		Side = std::max(16u, uint32_t(std::sqrt(count / 6.0) * 1.5));
		Near.resize(size_t(6) * Side * Side);
		Each(Near.size(), 64, [&](size_t cell) {
			const FaceAxes &axes = FACE_AXES[cell / (size_t(Side) * Side)];
			const size_t in = cell % (size_t(Side) * Side);
			const double right = (double(in % Side) + 0.5) / Side * 2.0 - 1.0;
			const double down = (double(in / Side) + 0.5) / Side * 2.0 - 1.0;
			PlanetPlace way;
			for (size_t axis = 0; axis < 3; ++axis)
				way[axis] = axes.Out[axis] + axes.Right[axis] * right + axes.Down[axis] * down;
			double most = -2.0;
			within(VecOf(detail::Unit(way)), 1.6 * Apart, [&](int32_t other, double near) {
				if (near > most) most = near, Near[cell] = other;
			});
		});
	}

	int32_t Spread::Nearest(const Vec &way) const {
		const uint32_t face = FaceOf(Place(way));
		const FaceAxes &axes = FACE_AXES[face];
		const PlanetPlace at = Place(way);
		const double out = detail::Dot(axes.Out, at);
		const auto place = [&](const std::array<int32_t, 3> &axis) {
			const double on = (detail::Dot(axis, at) / out + 1.0) * 0.5 * Side;
			return size_t(std::clamp(on, 0.0, Side - 1.0));
		};
		int32_t best = Near[(size_t(face) * Side + place(axes.Down)) * Side + place(axes.Right)];
		double most = Dot(way, At[size_t(best)]);
		for (bool better = true; better;) {
			better = false;
			for (size_t near = 0; near < NEAR; ++near) {
				const int32_t other = Beside[size_t(best)][near];
				const double close = Dot(way, At[size_t(other)]);
				if (close > most) most = close, best = other, better = true;
			}
		}
		return best;
	}

	std::vector<Crust> DriftPlates(const TerrainPlanet &planet, const Spread &spread, const Watch &watch) {
		Drift drift(planet, spread);
		drift.Begin();
		const int steps = int(std::lround(double(planet.Age) / STEP));
		for (int step = 0; step < steps; ++step) {
			if (!watch.Tell(PlanetBakeStep::Plates, double(step) / steps)) return {};
			drift.Advance();
		}
		return drift.End();
	}
}

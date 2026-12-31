// The land of a planet with a map, for one place or for eight at once. See `PlanetGround.cpp`.
//
// Included inside of a namespace after `EightLanes.inl`, once for each width of register.

// Eight rows of eight numbers, turned so that each comes out as eight of its own.
ENGINE_EIGHT_INLINE std::array<Eight, 8> Turned(const std::array<const float *, 8> &rows) {
	std::array<std::array<float, 8>, 8> out;
#if ENGINE_EIGHT_SSE
	for (size_t lanes = 0; lanes < 8; lanes += 4)
		for (size_t at = 0; at < 8; at += 4) {
			__m128 a = _mm_loadu_ps(rows[lanes] + at), b = _mm_loadu_ps(rows[lanes + 1] + at),
				   c = _mm_loadu_ps(rows[lanes + 2] + at), d = _mm_loadu_ps(rows[lanes + 3] + at);
			_MM_TRANSPOSE4_PS(a, b, c, d);
			_mm_storeu_ps(out[at].data() + lanes, a), _mm_storeu_ps(out[at + 1].data() + lanes, b);
			_mm_storeu_ps(out[at + 2].data() + lanes, c), _mm_storeu_ps(out[at + 3].data() + lanes, d);
		}
#else
	for (size_t at = 0; at < 8; ++at)
		for (size_t lane = 0; lane < 8; ++lane)
			out[at][lane] = rows[lane][at];
#endif
	std::array<Eight, 8> turned;
	for (size_t at = 0; at < 8; ++at)
		turned[at] = Eight(out[at].data());
	return turned;
}

// The same for eight places at once, each in a cell of its own or all in one.
struct EightInCells {
	// Of each corner, `LatticeCell` for the cells of all eight.
	std::array<Eight, 8> A, B, C;
	// Along each axis from the low corner and from the high one.
	std::array<Eight, 2> X, Y, Z;
	Eight Right, Up, On;

	ENGINE_EIGHT_INLINE EightInCells(uint64_t seed, const std::array<Eight, 3> &at) {
		const Eight lowX = Floor(at[0]), lowY = Floor(at[1]), lowZ = Floor(at[2]);
		X = {at[0] - lowX, at[0] - lowX - 1.0};
		Y = {at[1] - lowY, at[1] - lowY - 1.0};
		Z = {at[2] - lowZ, at[2] - lowZ - 1.0};
		Right = Smooth(X[0]), Up = Smooth(Y[0]), On = Smooth(Z[0]);
		const Eight::Lanes x = lowX.Out(), y = lowY.Out(), z = lowZ.Out();
		const bool one = !Any(Size(lowX - x[0]) + Size(lowY - y[0]) + Size(lowZ - z[0]) > Eight(0.0));
		if (one) {
			const LatticeCell &cell = LatticeOf(seed, int64_t(x[0]), int64_t(y[0]), int64_t(z[0]));
			for (size_t corner = 0; corner < 8; ++corner)
				A[corner] = double(cell.A[corner]), B[corner] = double(cell.B[corner]),
				C[corner] = double(cell.C[corner]);
			return;
		}
		// Copies, for one lane's cell may be kept where another's was.
		std::array<LatticeCell, 8> cells;
		std::array<const float *, 8> a, b, c;
		for (size_t lane = 0; lane < 8; ++lane) {
			cells[lane] = LatticeOf(seed, int64_t(x[lane]), int64_t(y[lane]), int64_t(z[lane]));
			a[lane] = cells[lane].A.data(), b[lane] = cells[lane].B.data(), c[lane] = cells[lane].C.data();
		}
		A = Turned(a), B = Turned(b), C = Turned(c);
	}
	ENGINE_EIGHT_INLINE Eight WeightOf(size_t corner) const {
		return ((corner & 1) != 0 ? Right : 1.0 - Right) * ((corner & 2) != 0 ? Up : 1.0 - Up) *
			   ((corner & 4) != 0 ? On : 1.0 - On);
	}
};
ENGINE_EIGHT_INLINE Eight Noise(uint64_t seed, const Eight &x, const Eight &y, const Eight &z) {
	const EightInCells in(seed, {x, y, z});
	std::array<Eight, 8> tall;
	for (size_t corner = 0; corner < 8; ++corner)
		tall[corner] = in.A[corner] * in.X[corner & 1] + in.B[corner] * in.Y[corner >> 1 & 1] +
					   in.C[corner] * in.Z[corner >> 2];
	const auto level = [&](size_t on) {
		return Mix(Mix(tall[on], tall[on + 1], in.Right), Mix(tall[on + 2], tall[on + 3], in.Right), in.Up);
	};
	return Mix(level(0), level(4), in.On) * 1.4;
}
ENGINE_EIGHT_INLINE std::array<Eight, 3>
Noises(uint64_t seed, const Eight &x, const Eight &y, const Eight &z) {
	const EightInCells in(seed, {x, y, z});
	std::array<Eight, 3> sum{0.0, 0.0, 0.0};
	for (size_t corner = 0; corner < 8; ++corner) {
		const Eight weight = in.WeightOf(corner);
		const Eight &a = in.A[corner], &b = in.B[corner], &c = in.C[corner];
		const Eight &alongX = in.X[corner & 1], &alongY = in.Y[corner >> 1 & 1], &alongZ = in.Z[corner >> 2];
		sum[0] += weight * (a * alongX + b * alongY + c * alongZ);
		sum[1] += weight * (b * alongX + c * alongY - a * alongZ);
		sum[2] += weight * (c * alongX - a * alongY + b * alongZ);
	}
	return {sum[0] * 1.4, sum[1] * 1.4, sum[2] * 1.4};
}

ENGINE_EIGHT_INLINE Fold<Eight>
Folds(uint64_t seed, const std::array<Eight, 3> &at, const std::array<Eight, 3> &across, double patch) {
	const EightInCells in(seed, at);
	Eight cosines = 0.0, sines = 0.0;
	for (size_t corner = 0; corner < 8; ++corner) {
		const Eight along = (in.X[corner & 1] - 0.35 * in.A[corner]) * across[0] +
							(in.Y[corner >> 1 & 1] - 0.35 * in.B[corner]) * across[1] +
							(in.Z[corner >> 2] - 0.35 * in.C[corner]) * across[2];
		const Eight turns = along * patch, weight = in.WeightOf(corner);
		cosines += weight * Round(turns + 0.25), sines += weight * Round(turns);
	}
	return {cosines, sines, -2.0 * std::numbers::pi * sines};
}
// As `Wavered` for one.
ENGINE_EIGHT_INLINE std::array<Eight, 3>
Wavered(uint64_t seed, const std::array<Eight, 3> &way, double cells) {
	std::array<Eight, 3> out = way;
	double wave = 1.9, far = 0.75;
	for (uint64_t octave = 0; octave < 2; ++octave, wave *= 0.43, far *= 0.4) {
		const double by = cells / wave;
		const std::array<Eight, 3> off = Noises(seed + octave, way[0] * by, way[1] * by, way[2] * by);
		for (size_t axis = 0; axis < 3; ++axis)
			out[axis] += off[axis] * (far / cells);
	}
	const Eight one = 1.0 / Root(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
	return {out[0] * one, out[1] * one, out[2] * one};
}

// Everything a height is made of is for one place or for eight at once.
//@{
template <class N> using Place = std::array<N, 3>;
template <class N> ENGINE_EIGHT_INLINE N Along(const Place<N> &a, const Place<N> &b) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
template <class N> ENGINE_EIGHT_INLINE Place<N> Across(const Place<N> &a, const Place<N> &b) {
	return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
template <class N, class By> ENGINE_EIGHT_INLINE Place<N> Times(const Place<N> &a, const By &by) {
	return {a[0] * by, a[1] * by, a[2] * by};
}
// @param where The others stay as they are.
template <class N, class Where>
ENGINE_EIGHT_INLINE void Add(Place<N> &to, const Place<N> &what, const N &by, const Where &where) {
	for (size_t axis = 0; axis < 3; ++axis)
		to[axis] = Pick(where, to[axis] + what[axis] * by, to[axis]);
}
// The larger of two, round where they meet.
template <class N> ENGINE_EIGHT_INLINE N Larger(const N &a, const N &b, double round) {
	const N off = a - b;
	return 0.5 * (a + b + Root(off * off + round * round));
}
// As `std::clamp`.
//
// @param low Not over `high`.
template <class N> ENGINE_EIGHT_INLINE N Within(const N &a, const N &low, const N &high) {
	return Least(Most(a, low), high);
}
// As `AngleOf` for one.
ENGINE_EIGHT_INLINE Eight AngleOf(const Eight &tangent) {
	const Eight half = tangent / (1.0 + Root(1.0 + tangent * tangent)), at = half * half;
	const Eight series = 0.9999999999661107 +
						 at * (-0.3333333151567854 +
							   at * (0.19999840174302363 +
									 at * (-0.14280409257423843 +
										   at * (0.11026276090174333 +
												 at * (-0.08378054356199918 + at * 0.04547584360557167)))));
	return 2.0 * half * series;
}
// A lattice of its own for each set of waves, or their lattices would show together.
template <class N> ENGINE_EIGHT_INLINE Place<N> Turned(const Place<N> &at) {
	return {
		-(at[1] * 0.8 + at[2] * 0.6),
		at[0] * 0.8 + at[1] * 0.36 - at[2] * 0.48,
		at[0] * 0.6 - at[1] * 0.48 + at[2] * 0.64,
	};
}
//@}

// What the map says of eight places.
struct EightMapPlaces {
	Eight Height, Sea, Lake, Water, Moisture, Rock, Folded;
	Place<Eight> Slope, Fold;
};
ENGINE_EIGHT_INLINE Eight EachOf(const std::array<PlanetMapPlace, 8> &of, double PlanetMapPlace::*part) {
	return {
		of[0].*part, of[1].*part, of[2].*part, of[3].*part, of[4].*part, of[5].*part, of[6].*part, of[7].*part
	};
}
ENGINE_EIGHT_INLINE Place<Eight>
EachOf(const std::array<PlanetMapPlace, 8> &of, PlanetPlace PlanetMapPlace::*part) {
	Place<Eight> out;
	for (size_t axis = 0; axis < 3; ++axis)
		out[axis] = {
			(of[0].*part)[axis],
			(of[1].*part)[axis],
			(of[2].*part)[axis],
			(of[3].*part)[axis],
			(of[4].*part)[axis],
			(of[5].*part)[axis],
			(of[6].*part)[axis],
			(of[7].*part)[axis]
		};
	return out;
}

// Where eight places are on one face of a map.
struct OnFace {
	uint32_t Face = 0;
	// Along the axes of the face, and the last two as a column and a row.
	Eight Out, Right, Down, Column, Row;
	// Whether all of them are on it, and whether no other face has a cell in reach of one.
	bool All = false, Alone = false;

	ENGINE_EIGHT_INLINE OnFace(const PlanetMap &map, const Place<Eight> &way) {
		const double side = map.About().Side;
		Face = FaceOf({way[0].Out()[0], way[1].Out()[0], way[2].Out()[0]});
		const FaceAxes &axes = FACE_AXES[Face];
		Out = On(axes.Out, way), Right = On(axes.Right, way), Down = On(axes.Down, way);
		const Eight atX = Right / Out, atY = Down / Out;
		All = !Any(Eight(0.0) > Out) && !Any(Most(Size(atX), Size(atY)) > 0.9999);
		if (!All) return;
		Column = (AngleOf(atX) * (2.0 / std::numbers::pi) + 0.5) * side;
		Row = (AngleOf(atY) * (2.0 / std::numbers::pi) + 0.5) * side;
		// The widest reach of a cell is 2.4 of them.
		constexpr double EDGE = 4.0;
		const Eight nearest = Least(Least(Column, Row), Least(side - Column, side - Row));
		Alone = !Any(EDGE > nearest);
	}
	ENGINE_EIGHT_INLINE static Eight On(const std::array<int32_t, 3> &axis, const Place<Eight> &way) {
		return double(axis[0]) * way[0] + double(axis[1]) * way[1] + double(axis[2]) * way[2];
	}
};

// What the cells round eight places on one face give them, step for step as in
// `PlanetMap::Gather`.
//
// @return False when it is not for this: `out` is not whole then.
ENGINE_EIGHT_INLINE bool
MapOnFace(const PlanetMap &map, const Place<Eight> &way, const OnFace &on, EightMapPlaces &out) {
	const PlanetMapAbout &about = map.About();
	const auto side = int32_t(about.Side);
	const double cells = side * (2.0 / std::numbers::pi), reach = REACH / cells;
	const double share = 1.0 / (reach * reach);
	const FaceAxes &axes = FACE_AXES[on.Face];
	const Eight atX = on.Right / on.Out, atY = on.Down / on.Out;
	const Eight wide = 1.0 + atX * atX, high = 1.0 + atY * atY;
	const Eight overX = 1.05 * REACH * Root(1.0 + atY * atY / wide);
	const Eight overY = 1.05 * REACH * Root(1.0 + atX * atX / high);
	const Eight column = AngleOf(atX) * cells + 0.5 * side - 0.5;
	const Eight row = AngleOf(atY) * cells + 0.5 * side - 0.5;
	// Before the first and the last that each asks for.
	const Eight beforeX = Floor(column - overX), lastX = Floor(column + overX);
	const Eight beforeY = Floor(row - overY), lastY = Floor(row + overY);
	const auto least = [](const Eight &of)
						   ENGINE_EIGHT_LAMBDA { return int32_t(std::ranges::min(of.Out())); };
	const auto most = [](const Eight &of) ENGINE_EIGHT_LAMBDA { return int32_t(std::ranges::max(of.Out())); };
	const int32_t fromX = least(beforeX) + 1, toX = most(lastX), fromY = least(beforeY) + 1,
				  toY = most(lastY);
	constexpr int32_t WIDEST = 6;
	if (toX - fromX >= WIDEST || toY - fromY >= WIDEST) return false;
	const PlanetCell *const face = map.Cells().data() + size_t(on.Face) * size_t(side) * size_t(side);
	for (int32_t y = fromY; y <= toY; ++y)
		for (int32_t x = fromX; x <= toX; ++x)
			if (face[size_t(y) * size_t(side) + size_t(x)].IsLake()) return false;

	const auto upright = Size(way[1]) < 0.7;
	Place<Eight> east{
		Pick(upright, way[2], 0.0), Pick(upright, 0.0, -way[2]), Pick(upright, -way[0], way[1])
	};
	const Eight length = Root(Along(east, east));
	for (Eight &part : east)
		part = part / length;
	const Place<Eight> north = Across(way, east);
	const Eight rightEast = OnFace::On(axes.Right, east), rightNorth = OnFace::On(axes.Right, north);
	const Eight downEast = OnFace::On(axes.Down, east), downNorth = OnFace::On(axes.Down, north);

	const std::span<const double> tangents = map.Columns();
	const std::array<FoldWay, FOLDS> &folds = FoldWays();
	std::array<EightWhich, WIDEST> columns;
	for (int32_t x = fromX; x <= toX; ++x)
		columns[size_t(x - fromX)] = Both(Eight(double(x)) > beforeX, lastX > double(x) - 0.5);
	Eight sum = 0.0, high0 = 0.0, moist = 0.0, rock = 0.0, sea = 0.0, foldAlong = 0.0, foldAcross = 0.0;
	Place<Eight> turns{0.0, 0.0, 0.0}, lifts{0.0, 0.0, 0.0};
	for (int32_t y = fromY; y <= toY; ++y) {
		const double tangentY = tangents[size_t(y)], under = 1.0 + tangentY * tangentY;
		const Eight level0 = on.Out + tangentY * on.Down;
		const EightWhich inRow = Both(Eight(double(y)) > beforeY, lastY > double(y) - 0.5);
		for (int32_t x = fromX; x <= toX; ++x) {
			const double tangentX = tangents[size_t(x)], square = under + tangentX * tangentX;
			const Eight along = level0 + tangentX * on.Right;
			const Eight scaled = square / (along * along);
			Eight near = 1.0 - (scaled - 1.0) * share;
			const EightWhich counts = Both(Both(inRow, columns[size_t(x - fromX)]), near > Eight(0.0));
			if (!Any(counts)) continue;
			near = Pick(counts, near, 0.0);
			const PlanetCell &cell = face[size_t(y) * size_t(side) + size_t(x)];
			const Eight weight = near * near * near;
			const double tall = cell.Height;
			sum += weight, high0 += weight * tall;
			const Eight turn = near * near * scaled / along, lift = turn * tall;
			turns[0] += turn, turns[1] += turn * tangentX, turns[2] += turn * tangentY;
			lifts[0] += lift, lifts[1] += lift * tangentX, lifts[2] += lift * tangentY;
			moist += weight * double(cell.Moisture);
			rock += weight * double(cell.Way >> 4);
			if (cell.IsSea()) sea += weight;
			if (const uint32_t young = cell.Fold >> 5; young != 0) {
				const FoldWay &fold = folds[cell.Fold & 31];
				const Eight toEast = fold.Right * rightEast + fold.Down * downEast;
				const Eight toNorth = fold.Right * rightNorth + fold.Down * downNorth;
				const Eight much = weight * double(young) / Most(toEast * toEast + toNorth * toNorth, 1.0e-9);
				foldAlong += much * (toEast * toEast - toNorth * toNorth);
				foldAcross += much * 2.0 * toEast * toNorth;
			}
		}
	}

	const double step = (double(about.Highest) - double(about.Lowest)) / 65535.0;
	const Eight mean = high0 / sum;
	out.Height = double(about.Lowest) + mean * step;
	Place<Eight> up;
	for (size_t axis = 0; axis < 3; ++axis) {
		const double of0 = axes.Out[axis], of1 = axes.Right[axis], of2 = axes.Down[axis];
		const Eight shift = of0 * turns[0] + of1 * turns[1] + of2 * turns[2];
		const Eight rise = of0 * lifts[0] + of1 * lifts[1] + of2 * lifts[2];
		up[axis] = rise - mean * shift;
	}
	const Eight outwards = Along(up, way);
	const Eight scale = 6.0 * share / sum * step / double(about.Radius);
	for (size_t axis = 0; axis < 3; ++axis)
		out.Slope[axis] = (up[axis] - outwards * way[axis]) * scale;
	out.Sea = sea / sum;
	out.Lake = out.Water = 0.0;
	out.Moisture = moist / sum / 255.0;
	out.Rock = rock / sum / 15.0;
	const Eight folded = Root(foldAlong * foldAlong + foldAcross * foldAcross);
	const EightWhich any = folded > 1.0e-9;
	out.Folded = Pick(any, Least(folded / sum / 7.0, 1.0), 0.0);
	const Eight cosine = foldAlong / folded;
	const Eight half = Root(Most(0.5 + 0.5 * cosine, 0.0));
	const Eight rest = Root(Most(0.5 - 0.5 * cosine, 0.0)) * Pick(foldAcross < 0.0, -1.0, 1.0);
	for (size_t axis = 0; axis < 3; ++axis)
		out.Fold[axis] = Pick(any, east[axis] * half + north[axis] * rest, 0.0);
	return true;
}

ENGINE_EIGHT_INLINE PlanetMapPlace MapAt(const PlanetMap &map, const Place<double> &way) {
	return map.At(way);
}
// `PlanetMap::Gather` for eight. For any that lie far apart, at the edge of a face or by a lake
// it asks one by one.
ENGINE_EIGHT_INLINE EightMapPlaces MapAt(const PlanetMap &map, const Place<Eight> &way) {
	EightMapPlaces place;
	if (const OnFace on(map, way); on.Alone && MapOnFace(map, way, on, place)) return place;
	const Eight::Lanes x = way[0].Out(), y = way[1].Out(), z = way[2].Out();
	std::array<PlanetMapPlace, 8> of;
	for (size_t lane = 0; lane < 8; ++lane)
		of[lane] = map.At({x[lane], y[lane], z[lane]});
	return {
		EachOf(of, &PlanetMapPlace::Height),
		EachOf(of, &PlanetMapPlace::Sea),
		EachOf(of, &PlanetMapPlace::Lake),
		EachOf(of, &PlanetMapPlace::Water),
		EachOf(of, &PlanetMapPlace::Moisture),
		EachOf(of, &PlanetMapPlace::Rock),
		EachOf(of, &PlanetMapPlace::Folded),
		EachOf(of, &PlanetMapPlace::Slope),
		EachOf(of, &PlanetMapPlace::Fold)
	};
}

// Cuts the beds and valleys of rivers into the land.
ENGINE_EIGHT_INLINE double Carved(
	const LandNumbers &land,
	const Place<double> &way,
	double height,
	const PlanetMapPlace &place,
	double given
) {
	return land.Rivers->Carve(
		way, land.Map->CellAt(way), height, place.Rock, given, {place.Lake, place.Water}
	);
}
// Most cells have none near, so where one has it is asked for one by one.
ENGINE_EIGHT_INLINE Eight Carved(
	const LandNumbers &land,
	const Place<Eight> &way,
	const Eight &height,
	const EightMapPlaces &place,
	const Eight &given
) {
	std::array<uint32_t, 8> cells;
	const Eight::Lanes x = way[0].Out(), y = way[1].Out(), z = way[2].Out();
	if (const OnFace on(*land.Map, way); on.All) {
		const uint32_t side = land.Map->About().Side;
		const Eight::Lanes column = Within<Eight>(Floor(on.Column), 0.0, side - 1.0).Out();
		const Eight::Lanes row = Within<Eight>(Floor(on.Row), 0.0, side - 1.0).Out();
		for (size_t lane = 0; lane < 8; ++lane)
			cells[lane] = (on.Face * side + uint32_t(row[lane])) * side + uint32_t(column[lane]);
	} else
		for (size_t lane = 0; lane < 8; ++lane)
			cells[lane] = land.Map->CellAt({x[lane], y[lane], z[lane]});
	bool any = false;
	for (const uint32_t cell : cells)
		any = any || land.Rivers->RunsBy(cell);
	if (!any) return height;
	const Eight::Lanes rock = place.Rock.Out(), slope = given.Out(), lake = place.Lake.Out(),
					   water = place.Water.Out();
	Eight::Lanes lands = height.Out();
	for (size_t lane = 0; lane < 8; ++lane)
		if (land.Rivers->RunsBy(cells[lane]))
			lands[lane] = land.Rivers->Carve(
				{x[lane], y[lane], z[lane]},
				cells[lane],
				lands[lane],
				rock[lane],
				slope[lane],
				{lake[lane], water[lane]}
			);
	return Eight(lands.data());
}

// @tparam N `double` for one place, or `Eight`.
// @param way  From the middle, of length one.
// @param cell Metres. What is finer than that is left out.
template <class N>
ENGINE_EIGHT_INLINE N LandHeight(const LandNumbers &land, const Place<N> &way, double cell) {
	// The one that asks for the land without rivers is `PlanetRivers::Make`, before there are any.
	const uint64_t seed = Mix(uint64_t(land.Seed) + 3);
	const double radius = land.Radius, Cell = land.Cell;
	const auto place = MapAt(*land.Map, Wavered(PlacesSeed(land.Seed), way, radius / Cell));
	const PlanetMapAbout &about = land.Map->About();
	const double sea = double(about.SeaLevel);
	const Place<N> at = Times(way, radius);
	// Of a map that was baked for another size, and so stretched.
	const double stretch = double(about.Radius) / radius;
	Place<N> rise = Times(place.Slope, stretch);
	const N given = Root(Along(rise, rise));
	N height = place.Height;

	// Little is put on beside water, or a level shore would be all pools and mounds.
	const N over = height - sea;
	const N calm = Mix(0.25, 1.0, Step(0.0, 0.035 * Cell, Size(over) - 0.002 * Cell)) *
				   (1.0 - 0.8 * Step(0.05, 0.6, place.Lake));
	const N dryLand = about.HasSea ? Step(-0.02 * Cell, 0.02 * Cell, over) : N(1.0);
	const N steepLand = Step(0.03, 0.3, given);

	// Furrows down the slope, each smaller set down the slope with the larger ones in it,
	// so gullies join into valleys. See `IslandGround.cpp`.
	Place<N> from = at;
	double wave = 1.1 * Cell;
	const auto furrow = [&](uint64_t octave, const N &share) ENGINE_EIGHT_LAMBDA {
		constexpr double PATCH = 1.25;
		from = Turned(from);
		const N out = -Along(rise, way);
		for (size_t axis = 0; axis < 3; ++axis)
			rise[axis] += way[axis] * out;
		const N square = Along(rise, rise);
		// Some centimetres less, so that level land has none and costs nothing.
		const N deep = 0.085 * wave * calm * share * Mix(0.5, 1.0, dryLand) * square / (0.1 + square) - 0.05;
		if (const auto cuts = deep > 0.0; Any(cuts)) {
			const Place<N> across = Times(Across(way, rise), 1.0 / Root(square));
			const Fold<N> cut = Folds(
				seed + 21 + octave * 0xe7037ed1a0b428dbull,
				Times(from, 1.0 / (wave * PATCH)),
				// The lattice is turned, so the way across is as well.
				Turned(across),
				PATCH
			);
			height = Pick(cuts, height + deep * cut.Height, height);
			Add(rise, across, deep / wave * cut.Rise, cuts);
		}
		wave *= 0.47;
	};
	if (wave * 0.4 > cell) furrow(0, 1.0);

	// Ridges along the folds: sharp ones on a young chain and round ones on an old.
	// Close to a sharp crest the way down turns round within some metres, and furrows that
	// turned with it would stand up as walls.
	N clear = 1.0;
	const N chain = place.Folded * steepLand * calm;
	if (const auto folded = chain > 0.0; Any(folded)) {
		const double wide = 1.5 * Cell;
		constexpr double PATCH = 1.6;
		const Place<N> across = Across(way, place.Fold);
		const Fold<N> fold = Folds(seed + 11, Times(at, 1.0 / (wide * PATCH)), across, PATCH);
		const N root = Root(fold.Height * fold.Height + 0.03);
		const N sharp = Step(0.25, 0.75, place.Folded);
		const N deep = 0.075 * wide * chain;
		height = Pick(folded, height + deep * Mix(fold.Height, 1.0 - 2.0 * root, sharp), height);
		Add(rise, across, deep / wide * fold.Rise * Mix(1.0, -2.0 * fold.Height / root, sharp), folded);
		clear = Pick(folded, Mix(1.0, Step(0.0, 0.5, Size(fold.Height)), chain * sharp), clear);
	}

	for (uint64_t octave = 1; octave < 8 && wave > NARROWEST && wave * 0.4 > cell; ++octave)
		furrow(octave, clear);
	const N steep = Root(Along(rise, rise));

	// Hills on level land and stones on steep land, sharp where the rock is bare.
	{
		const N rough =
			Mix(0.0045 + 0.007 * place.Rock, 0.03, Step(0.05, 0.7, steep)) * calm * Mix(0.55, 1.0, dryLand);
		const N bare = place.Rock * Step(0.25, 0.8, steep);
		from = at, wave = std::min(1.9 * Cell, 2'400.0);
		for (int octave = 0; octave < 14 && wave > FINEST && wave > cell; ++octave, wave *= 0.49) {
			from = Turned(from);
			const double by = 1.0 / wave;
			const N noise = Noise(
				seed + 41 + uint64_t(octave) * 0x8ebc6af09c88c6e3ull, from[0] * by, from[1] * by, from[2] * by
			);
			// Tussocks, hollows and knolls stand out more for their size than hills do, or level
			// land would be a floor to somebody on foot.
			const N close =
				Mix(1.0, Mix(4.0, 1.3, Step(0.05, 0.4, steep)), N(Step(1.0 / 90.0, 1.0 / 30.0, by)));
			height += rough * close * wave * Mix(noise, 0.7 - 2.0 * Root(noise * noise + 0.002), bare);
		}
	}

	// Dunes on dry, soft and level land, across the wind that blows along the belts.
	const N sandy = 1.0 - Step(0.08, 0.2, place.Moisture);
	N sand = sandy * dryLand * calm * (1.0 - Step(0.05, 0.14, given)) * (1.0 - Step(0.4, 0.62, place.Rock)) *
			 (1.0 - Step(0.75, 0.9, Size(way[1])));
	if (const auto dry = sand > 0.0; Any(dry)) {
		// They lie together in seas of sand, with bare plains between.
		const double wide = 1.0 / std::max(9.0 * Cell, 3'000.0);
		sand *= Step(-0.15, 0.3, Noise(seed + 61, at[0] * wide, at[1] * wide, at[2] * wide));
		if (const auto dunes = Both(dry, sand > 0.0); Any(dunes)) {
			constexpr double WAVE = 210.0, PATCH = 2.2, TALL = 24.0;
			const N ring = 1.0 / Root(way[0] * way[0] + way[2] * way[2]);
			const Place<N> wind{way[2] * ring, 0.0, -way[0] * ring};
			const Fold<N> dune = Folds(seed + 62, Times(at, 1.0 / (WAVE * PATCH)), wind, PATCH);
			// Long up the wind and short down it.
			const N part =
				Within<N>(0.5 + 0.5 * (0.8 * dune.Height + 0.45 * dune.Height * dune.Behind), 0.0, 1.0);
			height = Pick(dunes, height + sand * TALL * part * (0.4 + 0.6 * part), height);
		}
	}

	if (about.HasSea) {
		// Hard rock that falls steeply to the sea stands as a cliff, and all else runs out
		// in a beach.
		const N up = height - sea;
		if (const auto shore = Both(up > 0.0, up < 90.0); Any(shore)) {
			const N cliff = Step(0.025, 0.09, given) * Step(0.42, 0.62, place.Rock);
			const N beach = up * Mix(0.4, 1.0, Step(0.0, 9.0, up));
			const N top = 26.0 * Step(0.2, 2.6, up) * (1.0 - Step(20.0, 90.0, up));
			height = Pick(shore, sea + Mix(beach, up + top, cliff), height);
		}
		// Dry land that no sea is near lies over it, and the sea that no land is near under it.
		// Each bound is gone where there is as much of the one as of the other.
		const auto slack = [&](const N &share) ENGINE_EIGHT_LAMBDA {
			const N gone = Step(0.0, 0.5, share);
			return 0.03 * Cell * gone / Most(1.0 - gone, 1.0e-3);
		};
		const N wet = Most(place.Sea, place.Lake), dry = 1.0 - place.Sea;
		if (const auto lies = wet < 0.5; Any(lies))
			height = Pick(lies, Larger<N>(height, sea + 1.2 - slack(wet), 1.0), height);
		if (const auto lies = dry < 0.5; Any(lies))
			height = Pick(lies, -Larger<N>(-height, -(sea - 1.2 + slack(dry)), 1.0), height);
	}
	if (const auto lake = place.Lake > 0.0; Any(lake)) {
		// The shore runs where half of what is round it is lake, and wavers a little. The
		// land keeps over the water as far as the share of the lake tells of it.
		const double by = 1.0 / (0.7 * Cell);
		const N waver = 0.16 * Noise(seed + 71, at[0] * by, at[1] * by, at[2] * by) *
						Step(0.1, 0.3, place.Lake) * (1.0 - Step(0.7, 0.9, place.Lake));
		// From 0.5 far out to -0.5 in the middle.
		const N off = 0.5 - place.Lake - waver;
		const N near = 0.006 * Cell * off;
		const N far =
			Pick(off > 0.0, 1.2 * Cell * off, 0.12 * Cell * off - 2.0 * Cell * Step(0.65, 1.0, place.Lake));
		const N fades = 0.1 * Cell * (1.0 - Step(0.02, 0.14, place.Lake)) * (1.0 + 0.05 / place.Lake);
		height = Pick(
			lake,
			Within<N>(height, place.Water + Least(near, far) - fades, place.Water + Most(near, far) + fades),
			height
		);
	}
	// Last, for a river runs through the shore it comes to.
	if (land.Rivers != nullptr && cell < land.Rivers->Reach()) {
		height = Carved(land, way, height, place, given);
	}
	return Within<N>(height, land.Bottom, land.Top);
}

// @param ways Eight of them.
// @param out  As many.
[[maybe_unused]] void
LandHeights(const LandNumbers &land, const PlanetPlace *ways, double cell, double *out) {
	Place<Eight> way;
	for (size_t axis = 0; axis < 3; ++axis)
		way[axis] = {
			ways[0][axis],
			ways[1][axis],
			ways[2][axis],
			ways[3][axis],
			ways[4][axis],
			ways[5][axis],
			ways[6][axis],
			ways[7][axis]
		};
	std::ranges::copy(LandHeight(land, way, cell).Out(), out);
}

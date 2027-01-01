#include "ClusterFactor.hpp"

#include <cmath>
#include <utility>

namespace engine::physics {

	namespace factor {
		constexpr size_t N = CLUSTER_UNKNOWNS;

		// A Cholesky factor in place, its diagonal inverted. A direction nothing
		// resists gets no answer.
		void Factor(ClusterMatrix &own) {
			double (&m)[N][N] = own.At;
			for (size_t column = 0; column < N; column++) {
				double pivot = m[column][column];
				for (size_t k = 0; k < column; k++)
					pivot -= m[column][k] * m[column][k];
				const double inverse = pivot > 0.0 ? 1.0 / std::sqrt(pivot) : 0.0;
				m[column][column] = inverse;
				for (size_t row = column + 1; row < N; row++) {
					double value = m[row][column];
					for (size_t k = 0; k < column; k++)
						value -= m[row][k] * m[column][k];
					m[row][column] = value * inverse;
				}
			}
		}

		// One row of `Express`, of as many products as it has rows before it.
		// Their count is a constant, so the row stays in registers.
		template <size_t... Before>
		void ExpressRow(
			const ClusterMatrix &own, ClusterMatrix &__restrict shared, std::index_sequence<Before...>
		) {
			constexpr size_t ROW = sizeof...(Before);
			double kept[N];
			for (size_t column = 0; column < N; column++)
				kept[column] = shared.At[ROW][column];
			[[maybe_unused]] const auto take = [&](size_t k) {
				const double factor = own.At[ROW][k];
				for (size_t column = 0; column < N; column++)
					kept[column] -= factor * shared.At[k][column];
			};
			(take(Before), ...);
			for (size_t column = 0; column < N; column++)
				shared.At[ROW][column] = kept[column] * own.At[ROW][ROW];
		}

		// What hangs on a later body, in terms of the one just factored.
		void Express(const ClusterMatrix &own, ClusterMatrix &__restrict shared) {
			[&]<size_t... Rows>(std::index_sequence<Rows...>) {
				(ExpressRow(own, shared, std::make_index_sequence<Rows>{}), ...);
			}(std::make_index_sequence<N>{});
		}

		// `target -= a^T b`. A row of the target stays in registers while all six
		// products of it are taken off.
		void Subtract(const ClusterMatrix &a, const ClusterMatrix &b, ClusterMatrix &__restrict target) {
			for (size_t row = 0; row < N; row++) {
				double kept[N];
				for (size_t column = 0; column < N; column++)
					kept[column] = target.At[row][column];
				for (size_t k = 0; k < N; k++) {
					const double factor = a.At[k][row];
					for (size_t column = 0; column < N; column++)
						kept[column] -= factor * b.At[k][column];
				}
				for (size_t column = 0; column < N; column++)
					target.At[row][column] = kept[column];
			}
		}
	}

	void FactorCluster(const ClusterShape &shape, ClusterMatrix *own, ClusterMatrix *couplings) {
		for (uint32_t at = 0; at < shape.Count; at++) {
			const ClusterBody &body = shape.Bodies[at];
			const ClusterLink *links = shape.Links + body.FirstLink;
			const uint32_t *fill = shape.Fills + body.FirstFill;
			factor::Factor(own[at]);
			for (uint32_t a = 0; a < body.LinkCount; a++)
				factor::Express(own[at], couplings[links[a].Block]);
			for (uint32_t a = 0; a < body.LinkCount; a++) {
				const ClusterMatrix &shared = couplings[links[a].Block];
				factor::Subtract(shared, shared, own[links[a].Place]);
				for (uint32_t b = a + 1; b < body.LinkCount; b++)
					factor::Subtract(shared, couplings[links[b].Block], couplings[*fill++]);
			}
		}
	}

	void SolveFactored(
		const ClusterShape &shape,
		const ClusterMatrix *own,
		const ClusterMatrix *couplings,
		double (*push)[CLUSTER_UNKNOWNS]
	) {
		constexpr size_t N = CLUSTER_UNKNOWNS;
		// Each body out of those after it, then back.
		for (uint32_t at = 0; at < shape.Count; at++) {
			const ClusterBody &body = shape.Bodies[at];
			const double (&m)[N][N] = own[at].At;
			double (&x)[N] = push[at];
			for (size_t row = 0; row < N; row++) {
				for (size_t k = 0; k < row; k++)
					x[row] -= m[row][k] * x[k];
				x[row] *= m[row][row];
			}
			for (uint32_t link = body.FirstLink; link < body.FirstLink + body.LinkCount; link++) {
				const double (&shared)[N][N] = couplings[shape.Links[link].Block].At;
				double (&later)[N] = push[shape.Links[link].Place];
				double kept[N];
				for (size_t row = 0; row < N; row++)
					kept[row] = later[row];
				for (size_t k = 0; k < N; k++)
					for (size_t row = 0; row < N; row++)
						kept[row] -= shared[k][row] * x[k];
				for (size_t row = 0; row < N; row++)
					later[row] = kept[row];
			}
		}
		for (uint32_t at = shape.Count; at-- > 0;) {
			const ClusterBody &body = shape.Bodies[at];
			const double (&m)[N][N] = own[at].At;
			double (&x)[N] = push[at];
			for (uint32_t link = body.FirstLink; link < body.FirstLink + body.LinkCount; link++) {
				const double (&shared)[N][N] = couplings[shape.Links[link].Block].At;
				const double (&later)[N] = push[shape.Links[link].Place];
				for (size_t row = 0; row < N; row++) {
					const double (&line)[N] = shared[row];
					x[row] -= (line[0] * later[0] + line[2] * later[2] + line[4] * later[4]) +
							  (line[1] * later[1] + line[3] * later[3] + line[5] * later[5]);
				}
			}
			for (size_t row = N; row-- > 0;) {
				for (size_t k = row + 1; k < N; k++)
					x[row] -= m[k][row] * x[k];
				x[row] *= m[row][row];
			}
		}
	}
}

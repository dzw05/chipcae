#include "colagg.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <string>
#include <utility>

namespace chipcae::fem {
namespace {

void require(bool condition, const std::string& field) {
    if (!condition)
        throw ColaggUnsupported(field);
}

void check(PetscErrorCode error, const char* field) {
    require(error == PETSC_SUCCESS, field);
}

void validate_options(const ColaggOptions& options) {
    require(std::isfinite(options.rtol) && options.rtol > 0, "rtol must be finite and positive");
    require(std::isfinite(options.atol) && options.atol >= 0,
            "atol must be finite and nonnegative");
    require(options.max_iter > 0, "max_iter must be positive");
    require(options.chebyshev_degree > 0, "chebyshev_degree must be positive");
    require(options.inplane_m > 0, "inplane_m must be positive");
    require(options.inplane_n > 0, "inplane_n must be positive");
}

double coordinate_tolerance(const std::vector<double>& coordinates) {
    const auto [low, high] = std::minmax_element(coordinates.begin(), coordinates.end());
    return 64 * std::numeric_limits<double>::epsilon() * std::max(std::abs(*low), std::abs(*high));
}

std::vector<double> sorted_axis(std::vector<double> coordinates, double tolerance) {
    std::sort(coordinates.begin(), coordinates.end());
    std::vector<double> axis;
    for (const auto value : coordinates)
        if (axis.empty() || std::abs(value - axis.back()) > tolerance)
            axis.push_back(value);
    return axis;
}

std::size_t axis_index(const std::vector<double>& axis, double value, double tolerance) {
    auto position = std::lower_bound(axis.begin(), axis.end(), value);
    if (position != axis.begin() &&
        (position == axis.end() ||
         std::abs(value - *std::prev(position)) < std::abs(value - *position)))
        --position;
    require(position != axis.end() && std::abs(value - *position) <= tolerance,
            "column_id coordinates do not lie on the Cartesian axes");
    return static_cast<std::size_t>(position - axis.begin());
}

// Check the prescribed structural columns before any constraint-space policy is
// applied. Householder QR tests their scale without selecting a numerical rank.
void check_column_qr(const std::vector<std::size_t>& nodes, const std::vector<double>& z) {
    const std::size_t rows = 3 * nodes.size(), columns = nodes.size() == 1 ? 3 : 5;
    std::vector<double> a(rows * columns, 0.);
    double center = 0;
    for (const auto node : nodes)
        center += z[node] / static_cast<double>(nodes.size());
    for (std::size_t n = 0; n < nodes.size(); ++n) {
        for (std::size_t c = 0; c < 3; ++c)
            a[c * rows + 3 * n + c] = 1;
        if (columns == 5) {
            a[3 * rows + 3 * n + 1] = -(z[nodes[n]] - center);
            a[4 * rows + 3 * n] = z[nodes[n]] - center;
        }
    }
    std::array<double, 5> diagonal{};
    for (std::size_t j = 0; j < columns; ++j) {
        double norm = 0;
        for (std::size_t i = j; i < rows; ++i)
            norm = std::hypot(norm, a[j * rows + i]);
        require(std::isfinite(norm) && norm > 0, "QR failed for column-layer trials");
        const double alpha = -std::copysign(norm, a[j * rows + j]);
        diagonal[j] = std::abs(alpha);
        std::vector<double> reflector(rows - j);
        for (std::size_t i = j; i < rows; ++i)
            reflector[i - j] = a[j * rows + i];
        reflector[0] -= alpha;
        double reflector_norm = 0;
        for (const auto value : reflector)
            reflector_norm = std::hypot(reflector_norm, value);
        require(std::isfinite(reflector_norm) && reflector_norm > 0,
                "QR reflector failed for column-layer trials");
        for (auto& value : reflector)
            value /= reflector_norm;
        for (std::size_t c = j + 1; c < columns; ++c) {
            double dot = 0;
            for (std::size_t i = j; i < rows; ++i)
                dot += reflector[i - j] * a[c * rows + i];
            for (std::size_t i = j; i < rows; ++i)
                a[c * rows + i] -= 2 * dot * reflector[i - j];
        }
    }
    const double maximum = *std::max_element(diagonal.begin(), diagonal.end());
    for (std::size_t j = 0; j < columns; ++j)
        require(diagonal[j] > 1e-12 * maximum, "QR column-layer diagonal self-check failed");
}

void validate_inputs(Mat a,
                     const ColaggMaps& maps,
                     const ColaggCoordinates& xyz,
                     const ColaggConstraints& constraints,
                     const ColaggOptions& options) {
    require(a != nullptr, "A_q1 must be non-null");
    PetscInt rows = 0, columns = 0, block = 0;
    check(MatGetSize(a, &rows, &columns), "A_q1 size");
    require(rows == columns, "A_q1 must be square");
    require(rows > 0 && rows % 3 == 0, "A_q1 order must be positive and divisible by three");
    PetscBool sequential_aij = PETSC_FALSE;
    check(PetscObjectTypeCompare(reinterpret_cast<PetscObject>(a), MATSEQAIJ, &sequential_aij),
          "A_q1 AIJ type");
    require(sequential_aij == PETSC_TRUE, "A_q1 must be sequential AIJ");
    check(MatGetBlockSize(a, &block), "A_q1 block size");
    require(block == 3, "A_q1 block size must be three");
    const auto nodes = static_cast<std::size_t>(rows / 3);
    require(maps.column_id.size() == nodes, "column_id length must equal the node count");
    require(maps.layer_lo.size() == nodes, "layer_lo length must equal the node count");
    require(maps.layer_hi.size() == nodes, "layer_hi length must equal the node count");
    for (const auto& [values, field] :
         {std::pair{&xyz.x, "x"}, std::pair{&xyz.y, "y"}, std::pair{&xyz.z, "z"}}) {
        require(values->size() == nodes, std::string(field) + " length must equal the node count");
        require(std::all_of(values->begin(),
                            values->end(),
                            [](double value) { return std::isfinite(value); }),
                std::string(field) + " coordinates must be finite");
    }
    require(constraints.essential_dofs.size() == 6, "essential_dofs must contain six indices");
    auto essential = constraints.essential_dofs;
    std::sort(essential.begin(), essential.end());
    require(essential.front() >= 0 && essential.back() < rows &&
                std::adjacent_find(essential.begin(), essential.end()) == essential.end(),
            "essential_dofs must be distinct and in range");
    validate_options(options);

    for (std::size_t node = 0; node < nodes; ++node) {
        require(maps.column_id[node] >= 0 && static_cast<std::size_t>(maps.column_id[node]) < nodes,
                "column_id must be nonnegative and in range");
        require(maps.layer_lo[node] >= 0 && static_cast<std::size_t>(maps.layer_lo[node]) < nodes,
                "layer_lo must be nonnegative and in range");
        require(maps.layer_hi[node] >= 0 && static_cast<std::size_t>(maps.layer_hi[node]) < nodes,
                "layer_hi must be nonnegative and in range");
        require(maps.layer_hi[node] >= maps.layer_lo[node] &&
                    maps.layer_hi[node] - maps.layer_lo[node] <= 1,
                "layer_lo/layer_hi must identify one layer or adjacent interface layers");
    }
    const auto column_count =
        static_cast<std::size_t>(*std::max_element(maps.column_id.begin(), maps.column_id.end())) +
        1;
    const int last_layer = *std::max_element(maps.layer_hi.begin(), maps.layer_hi.end());
    require(static_cast<std::size_t>(last_layer) + 1 <= nodes / column_count,
            "layer map contains an empty column-layer aggregate");
    std::vector<std::vector<std::size_t>> column_nodes(column_count);
    std::map<std::pair<int, int>, std::vector<std::size_t>> groups;
    for (std::size_t node = 0; node < nodes; ++node) {
        column_nodes[static_cast<std::size_t>(maps.column_id[node])].push_back(node);
        groups[{maps.column_id[node], maps.layer_lo[node]}].push_back(node);
    }
    const double xtol = coordinate_tolerance(xyz.x), ytol = coordinate_tolerance(xyz.y),
                 ztol = coordinate_tolerance(xyz.z);
    std::vector<double> x, y;
    for (auto& column : column_nodes) {
        require(!column.empty(), "column_id map contains an empty column");
        std::sort(column.begin(), column.end(), [&](auto left, auto right) {
            return xyz.z[left] < xyz.z[right];
        });
        const auto first = column.front();
        x.push_back(xyz.x[first]);
        y.push_back(xyz.y[first]);
        for (std::size_t k = 0; k < column.size(); ++k) {
            const auto node = column[k];
            require(std::abs(xyz.x[node] - xyz.x[first]) <= xtol &&
                        std::abs(xyz.y[node] - xyz.y[first]) <= ytol,
                    "column_id nodes must share x and y coordinates");
            if (k > 0) {
                require(xyz.z[node] - xyz.z[column[k - 1]] > ztol,
                        "z coordinates must be distinct within each column");
                require(maps.layer_lo[node] == maps.layer_hi[column[k - 1]],
                        "layer interfaces must belong to the lower layer");
            }
        }
        require(maps.layer_lo[first] == 0 && maps.layer_hi[first] == 0 &&
                    maps.layer_lo[column.back()] == last_layer &&
                    maps.layer_hi[column.back()] == last_layer,
                "layer maps must include the bottom and top boundaries");
    }
    const auto xs = sorted_axis(x, xtol), ys = sorted_axis(y, ytol);
    require(xs.size() <= nodes / ys.size() && xs.size() * ys.size() == column_count,
            "column_id geometry must form a complete Cartesian grid");
    const auto& reference = column_nodes.front();
    for (std::size_t column = 0; column < column_count; ++column) {
        require(axis_index(xs, x[column], xtol) + xs.size() * axis_index(ys, y[column], ytol) ==
                    column,
                "column_id must equal i+(nx+1)*j on sorted Cartesian axes");
        const auto& current = column_nodes[column];
        require(current.size() == reference.size(), "z planes must match across columns");
        for (std::size_t k = 0; k < reference.size(); ++k) {
            require(std::abs(xyz.z[current[k]] - xyz.z[reference[k]]) <= ztol,
                    "z planes must match across columns");
            require(maps.layer_lo[current[k]] == maps.layer_lo[reference[k]] &&
                        maps.layer_hi[current[k]] == maps.layer_hi[reference[k]],
                    "layer maps must match across columns");
        }
        for (int layer = 0; layer <= last_layer; ++layer) {
            const auto group = groups.find({static_cast<int>(column), layer});
            require(group != groups.end() && !group->second.empty(),
                    "layer map contains an empty column-layer aggregate");
            check_column_qr(group->second, xyz.z);
        }
    }
}

} // namespace

ColaggHierarchy::~ColaggHierarchy() {
    (void)MatDestroy(&P1);
    (void)MatDestroy(&A1);
    (void)MatDestroy(&P2);
    (void)MatDestroy(&A0);
}

ColaggHierarchy::ColaggHierarchy(ColaggHierarchy&& other) noexcept {
    *this = std::move(other);
}

ColaggHierarchy& ColaggHierarchy::operator=(ColaggHierarchy&& other) noexcept {
    if (this == &other)
        return *this;
    (void)MatDestroy(&P1);
    (void)MatDestroy(&A1);
    (void)MatDestroy(&P2);
    (void)MatDestroy(&A0);
    P1 = std::exchange(other.P1, nullptr);
    A1 = std::exchange(other.A1, nullptr);
    P2 = std::exchange(other.P2, nullptr);
    A0 = std::exchange(other.A0, nullptr);
    n_q1 = std::exchange(other.n_q1, 0);
    n_colagg = std::exchange(other.n_colagg, 0);
    n_coarse = std::exchange(other.n_coarse, 0);
    n_rank3_aggregates_p1 = std::exchange(other.n_rank3_aggregates_p1, 0);
    n_rank_deficient_aggregates_p2 = std::exchange(other.n_rank_deficient_aggregates_p2, 0);
    return *this;
}

ColaggHierarchy build_colagg_hierarchy(Mat A_q1,
                                       const ColaggMaps& maps,
                                       const ColaggCoordinates& xyz,
                                       const ColaggConstraints& constraints,
                                       const ColaggOptions& options) {
    validate_inputs(A_q1, maps, xyz, constraints, options);
    // Aggregation and solver stubs remain pending the constraint-space, P2 rank,
    // smoothing, and constrained-Galerkin definitions. Do not invent a policy
    // that changes fixed ranks or weakens the acceptance assertions.
    return {};
}

void setup_colagg_ksp(KSP, Mat, const ColaggHierarchy&, Mat, Mat, const ColaggOptions&) {}

ColaggSolveRecord solve_colagg(KSP, Vec, Vec, Mat, const ColaggOptions&) {
    return {};
}

} // namespace chipcae::fem

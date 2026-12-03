#include "colagg.hpp"

#include "batched_dense_lu.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <petscblaslapack.h>
#include <set>
#include <string>
#include <sys/resource.h>
#include <utility>

namespace chipcae::fem {
namespace {

void require(bool condition, const std::string& field) {
    if (!condition)
        throw ColaggUnsupported(field);
}

void check(PetscErrorCode error, const char* field) {
    if (error == PETSC_ERR_MAT_LU_ZRPVT)
        throw std::runtime_error(std::string("zero pivot: ") + field);
    if (error != PETSC_SUCCESS)
        throw std::runtime_error(std::string(field) + " PETSc error " + std::to_string(error));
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
    return 64 * std::numeric_limits<double>::epsilon() *
           std::max({1., std::abs(*low), std::abs(*high)});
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
    std::vector<bool> present(column_count, false);
    for (const auto column : maps.column_id)
        present[static_cast<std::size_t>(column)] = true;
    require(std::all_of(present.begin(), present.end(), [](bool value) { return value; }),
            "column_id must be contiguous starting at zero");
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

using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

template <typename T, PetscErrorCode (*Destroy)(T*)>
struct Owner {
    T value = nullptr;
    ~Owner() { (void)Destroy(&value); }
    Owner() = default;
    Owner(const Owner&) = delete;
    Owner& operator=(const Owner&) = delete;
    Owner(Owner&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    Owner& operator=(Owner&& other) noexcept {
        if (this != &other) {
            (void)Destroy(&value);
            value = std::exchange(other.value, nullptr);
        }
        return *this;
    }
    operator T() const { return value; }
    T* out() { return &value; }
};
using Matrix = Owner<Mat, MatDestroy>;
using Vector = Owner<Vec, VecDestroy>;
using Container = Owner<PetscContainer, PetscContainerDestroy>;
using NullSpace = Owner<MatNullSpace, MatNullSpaceDestroy>;

// PETSc containers retain shared metadata without extending the frozen internal
// hierarchy layout. Metadata never owns any matrix to which it is attached.
struct Metadata {
    Matrix q1;
    ColaggMaps maps;
    ColaggCoordinates xyz;
    ColaggConstraints constraints;
    ColaggOptions options;
    std::vector<PetscInt> column_offsets;
    double hierarchy_seconds = 0;
};

template <typename T>
PetscErrorCode destroy_context(void* context) noexcept {
    // PetscContainerSetCtxDestroy passes the address of the stored pointer
    // (PetscCtxDestroyFn), unlike the deprecated SetUserDestroy callback.
    auto** pointer = static_cast<std::shared_ptr<T>**>(context);
    delete *pointer;
    *pointer = nullptr;
    return PETSC_SUCCESS;
}

template <typename T>
void attach(PetscObject object, const char* key, const std::shared_ptr<T>& data) {
    Container container;
    check(PetscContainerCreate(PETSC_COMM_SELF, container.out()), "metadata container");
    auto context = std::make_unique<std::shared_ptr<T>>(data);
    check(PetscContainerSetPointer(container, context.get()), "metadata pointer");
    check(PetscContainerSetCtxDestroy(container, destroy_context<T>), "metadata destructor");
    (void)context.release();
    check(PetscObjectCompose(object, key, reinterpret_cast<PetscObject>(container.value)),
          "metadata attachment");
}

template <typename T>
std::shared_ptr<T> query(PetscObject object, const char* key, const char* field) {
    PetscObject container = nullptr;
    check(PetscObjectQuery(object, key, &container), field);
    require(container != nullptr, field);
    void* pointer = nullptr;
    check(PetscContainerGetPointer(reinterpret_cast<PetscContainer>(container), &pointer), field);
    require(pointer != nullptr, field);
    return *static_cast<std::shared_ptr<T>*>(pointer);
}

using SparseRows = std::vector<std::vector<std::pair<PetscInt, double>>>;
Matrix sparse_matrix(SparseRows rows, PetscInt columns) {
    require(rows.size() < static_cast<std::size_t>(std::numeric_limits<PetscInt>::max()),
            "QR matrix row overflow");
    std::vector<PetscInt> offsets{0}, indices;
    std::vector<PetscScalar> entries;
    for (auto& row : rows) {
        std::sort(row.begin(), row.end());
        for (const auto& [column, value] : row) {
            // Drop exact zeros only; retain NaNs so numerical failures stay visible.
            if (std::abs(value) <= 0.)
                continue;
            indices.push_back(column);
            entries.push_back(value);
        }
        require(indices.size() < static_cast<std::size_t>(std::numeric_limits<PetscInt>::max()),
                "QR matrix nnz overflow");
        offsets.push_back(static_cast<PetscInt>(indices.size()));
    }
    Matrix result;
    check(MatCreate(PETSC_COMM_SELF, result.out()), "interpolation creation");
    check(MatSetSizes(
              result, PETSC_DECIDE, PETSC_DECIDE, static_cast<PetscInt>(rows.size()), columns),
          "interpolation size");
    check(MatSetType(result, MATSEQAIJ), "interpolation type");
    check(MatSeqAIJSetPreallocationCSR(result, offsets.data(), indices.data(), entries.data()),
          "interpolation CSR");
    check(MatSetBlockSize(result, 1), "modal block size");
    return result;
}

// Householder QR on structurally selected columns, with a deterministic positive
// first significant entry in each Q column. No numerical rank truncation.
std::vector<double> orthonormalize(std::vector<double> a, std::size_t rows, std::size_t columns) {
    require(columns > 0 && rows >= columns, "QR invalid structural rank");
    std::vector<std::vector<double>> reflectors;
    std::vector<double> diagonal;
    for (std::size_t j = 0; j < columns; ++j) {
        std::vector<double> v(rows - j);
        double norm = 0;
        for (std::size_t i = j; i < rows; ++i) {
            v[i - j] = a[j * rows + i];
            norm = std::hypot(norm, v[i - j]);
        }
        require(std::isfinite(norm) && norm > 0, "QR zero structural column");
        const double alpha = -std::copysign(norm, v[0]);
        diagonal.push_back(std::abs(alpha));
        v[0] -= alpha;
        double vnorm = 0;
        for (const auto value : v)
            vnorm = std::hypot(vnorm, value);
        require(std::isfinite(vnorm) && vnorm > 0, "QR invalid reflector");
        for (auto& value : v)
            value /= vnorm;
        for (std::size_t c = j + 1; c < columns; ++c) {
            double dot = 0;
            for (std::size_t i = j; i < rows; ++i)
                dot += v[i - j] * a[c * rows + i];
            for (std::size_t i = j; i < rows; ++i)
                a[c * rows + i] -= 2 * dot * v[i - j];
        }
        reflectors.push_back(std::move(v));
    }
    const auto maximum = *std::max_element(diagonal.begin(), diagonal.end());
    for (const auto value : diagonal)
        require(value > 1e-12 * maximum, "QR diagonal self-check failed");
    std::vector<double> q(rows * columns, 0.);
    for (std::size_t c = 0; c < columns; ++c) {
        q[c * rows + c] = 1;
        for (std::size_t jj = columns; jj-- > 0;) {
            double dot = 0;
            for (std::size_t i = jj; i < rows; ++i)
                dot += reflectors[jj][i - jj] * q[c * rows + i];
            for (std::size_t i = jj; i < rows; ++i)
                q[c * rows + i] -= 2 * dot * reflectors[jj][i - jj];
        }
        for (std::size_t i = 0; i < rows; ++i) {
            if (std::abs(q[c * rows + i]) <= 1e-14)
                continue;
            if (q[c * rows + i] < 0)
                for (std::size_t r = 0; r < rows; ++r)
                    q[c * rows + r] = -q[c * rows + r];
            break;
        }
    }
    return q;
}

std::array<double, 6> rbm_row(double x, double y, double z, int component) {
    if (component == 0)
        return {1, 0, 0, 0, z, -y};
    if (component == 1)
        return {0, 1, 0, -z, 0, x};
    return {0, 0, 1, y, -x, 0};
}

void near_nullspace(Mat a, const std::array<std::vector<double>, 6>& modes) {
    std::array<Vector, 6> vectors;
    std::array<Vec, 6> handles{};
    for (std::size_t c = 0; c < 6; ++c) {
        check(MatCreateVecs(a, vectors[c].out(), nullptr), "RBM vector");
        PetscScalar* values = nullptr;
        check(VecGetArray(vectors[c], &values), "RBM array");
        std::copy(modes[c].begin(), modes[c].end(), values);
        check(VecRestoreArray(vectors[c], &values), "RBM array restore");
        // Modified Gram-Schmidt with a second pass retains orthogonality when
        // translated coordinates make rotations nearly parallel to translations.
        for (int pass = 0; pass < 2; ++pass)
            for (std::size_t previous = 0; previous < c; ++previous) {
                PetscScalar dot = 0;
                check(VecDot(vectors[previous], vectors[c], &dot), "RBM orthogonality");
                check(VecAXPY(vectors[c], -dot, vectors[previous]), "RBM orthogonalization");
            }
        PetscReal norm = 0;
        check(VecNormalize(vectors[c], &norm), "RBM normalization");
        require(std::isfinite(norm) && norm > 0, "QR degenerate geometric RBMs");
        handles[c] = vectors[c];
    }
    NullSpace near;
    check(MatNullSpaceCreate(PETSC_COMM_SELF, PETSC_FALSE, 6, handles.data(), near.out()),
          "RBM near-nullspace");
    check(MatSetNearNullSpace(a, near), "RBM attachment");
}

std::array<std::vector<double>, 6> nodal_modes(const ColaggCoordinates& xyz) {
    std::array<std::vector<double>, 6> modes;
    for (auto& mode : modes)
        mode.resize(3 * xyz.x.size());
    for (std::size_t node = 0; node < xyz.x.size(); ++node)
        for (int c = 0; c < 3; ++c) {
            const auto row = rbm_row(xyz.x[node], xyz.y[node], xyz.z[node], c);
            for (std::size_t mode = 0; mode < 6; ++mode)
                modes[mode][3 * node + static_cast<std::size_t>(c)] = row[mode];
        }
    return modes;
}

double damping_radius(Mat a) {
    PetscInt n = 0;
    check(MatGetSize(a, &n, nullptr), "Lanczos order");
    Vector diagonal;
    check(MatCreateVecs(a, diagonal.out(), nullptr), "Lanczos diagonal");
    check(MatGetDiagonal(a, diagonal), "Lanczos diagonal values");
    PetscScalar* values = nullptr;
    check(VecGetArray(diagonal, &values), "Lanczos scaling");
    for (PetscInt i = 0; i < n; ++i) {
        require(std::isfinite(values[i]) && values[i] >= 0, "A1 diagonal for Lanczos");
        values[i] = values[i] > 0 ? 1 / std::sqrt(values[i]) : 1;
    }
    check(VecRestoreArray(diagonal, &values), "Lanczos scaling restore");
    Matrix scaled;
    check(MatDuplicate(a, MAT_COPY_VALUES, scaled.out()), "Lanczos operator");
    check(MatDiagonalScale(scaled, diagonal, diagonal), "symmetric diagonal scaling");
    std::vector<Vector> basis;
    std::vector<double> alpha, beta;
    Vector q;
    check(MatCreateVecs(a, q.out(), nullptr), "Lanczos initial vector");
    check(VecGetArray(q, &values), "Lanczos deterministic seed");
    for (PetscInt i = 0; i < n; ++i)
        values[i] =
            std::sin(static_cast<double>(i + 1)) + .25 * std::cos(static_cast<double>(3 * i + 1));
    check(VecRestoreArray(q, &values), "Lanczos seed restore");
    check(VecNormalize(q, nullptr), "Lanczos normalize");
    for (int step = 0; step < 10; ++step) {
        basis.push_back(std::move(q));
        Vector z;
        check(MatCreateVecs(a, z.out(), nullptr), "Lanczos work");
        check(MatMult(scaled, basis.back(), z), "Lanczos multiply");
        PetscScalar dot = 0;
        check(VecDot(basis.back(), z, &dot), "Lanczos Rayleigh quotient");
        alpha.push_back(dot);
        // Full reorthogonalization keeps the ten-step estimate deterministic.
        for (const auto& v : basis) {
            check(VecDot(v, z, &dot), "Lanczos reorthogonalization");
            check(VecAXPY(z, -dot, v), "Lanczos subtraction");
        }
        PetscReal norm = 0;
        check(VecNorm(z, NORM_2, &norm), "Lanczos next norm");
        if (step == 9 || norm <= 64 * std::numeric_limits<double>::epsilon())
            break;
        beta.push_back(norm);
        check(VecScale(z, 1 / norm), "Lanczos next vector");
        q = std::move(z);
    }
    const auto m = static_cast<PetscBLASInt>(alpha.size());
    std::vector<double> tridiagonal(static_cast<std::size_t>(m * m), 0.), eigen(alpha.size()),
        work(64 * alpha.size());
    for (PetscBLASInt i = 0; i < m; ++i) {
        tridiagonal[static_cast<std::size_t>(i * m + i)] = alpha[static_cast<std::size_t>(i)];
        if (i + 1 < m) {
            tridiagonal[static_cast<std::size_t>(i * m + i + 1)] =
                beta[static_cast<std::size_t>(i)];
            tridiagonal[static_cast<std::size_t>((i + 1) * m + i)] =
                beta[static_cast<std::size_t>(i)];
        }
    }
    PetscBLASInt info = 0;
    const PetscBLASInt lwork = 64 * m;
    LAPACKsyev_("N", "U", &m, tridiagonal.data(), &m, eigen.data(), work.data(), &lwork, &info);
    require(info == 0 && eigen.back() > 0 && std::isfinite(eigen.back()),
            "Lanczos eigenvalue failure");
    return eigen.back();
}

void galerkin(Mat a, Mat p, Mat* result) {
    Matrix raw;
    check(MatPtAP(a, p, MAT_INITIAL_MATRIX, PETSC_DEFAULT, raw.out()), "Galerkin MatPtAP");
    check(MatSetBlockSize(raw, 1), "modal Galerkin block size");
    *result = std::exchange(raw.value, nullptr);
}

struct Aggregate {
    std::vector<std::size_t> nodes;
    PetscInt first = 0, count = 0;
};

struct ColumnBlocks {
    std::vector<PetscInt> offsets;
    std::vector<PetscInt> dofs, packed_index;
    std::vector<double> work;
    detail::BatchedDenseLU blocks;
    explicit ColumnBlocks(std::vector<PetscInt> input) : offsets(std::move(input)) {}
    explicit ColumnBlocks(const ColaggMaps& maps) : offsets{0} {
        // Q1 rows retain the caller's nodal order, unlike the contiguous modal columns.
        std::map<int, std::vector<PetscInt>> columns;
        for (std::size_t node = 0; node < maps.column_id.size(); ++node)
            for (PetscInt component = 0; component < 3; ++component)
                columns[maps.column_id[node]].push_back(static_cast<PetscInt>(3 * node) +
                                                        component);
        for (const auto& [column, indices] : columns) {
            dofs.insert(dofs.end(), indices.begin(), indices.end());
            offsets.push_back(static_cast<PetscInt>(dofs.size()));
        }
        packed_index.resize(dofs.size());
        work.resize(dofs.size());
        for (std::size_t i = 0; i < dofs.size(); ++i)
            packed_index[static_cast<std::size_t>(dofs[i])] = static_cast<PetscInt>(i);
    }
    void setup(PC pc) {
        if (blocks.blocks() != 0)
            return;
        std::vector<std::int64_t> first;
        std::vector<int> sizes;
        for (std::size_t c = 0; c + 1 < offsets.size(); ++c) {
            const auto n = offsets[c + 1] - offsets[c];
            require(n > 0 && n <= std::numeric_limits<int>::max(), "column block size");
            first.push_back(offsets[c]);
            sizes.push_back(static_cast<int>(n));
        }
        blocks.resize(std::move(first), std::move(sizes));
        Mat a = nullptr;
        check(PCGetOperators(pc, &a, nullptr), "column operator");
        PetscInt rows = 0;
        check(MatGetSize(a, &rows, nullptr), "column operator size");
        require(rows == offsets.back(), "column blocks must cover the operator");
        for (std::size_t c = 0; c < blocks.blocks(); ++c) {
            const PetscInt begin = offsets[c], n = offsets[c + 1] - begin;
            for (PetscInt r = 0; r < n; ++r) {
                const auto row =
                    dofs.empty() ? begin + r : dofs[static_cast<std::size_t>(begin + r)];
                PetscInt count = 0;
                const PetscInt* columns = nullptr;
                const PetscScalar* values = nullptr;
                check(MatGetRow(a, row, &count, &columns, &values), "column block row");
                for (PetscInt j = 0; j < count; ++j) {
                    const auto column = packed_index.empty()
                                            ? columns[j]
                                            : packed_index[static_cast<std::size_t>(columns[j])];
                    if (column >= begin && column < begin + n)
                        blocks.block(c)[(column - begin) * n + r] = values[j];
                }
                check(MatRestoreRow(a, row, &count, &columns, &values), "column row restore");
            }
        }
        require(blocks.factor() < 0, "zero pivot in column BatchedDenseLU");
    }
};

PetscErrorCode setup_blocks(PC pc) noexcept {
    ColumnBlocks* context = nullptr;
    PetscCall(PCShellGetContext(pc, &context));
    try {
        context->setup(pc);
        return PETSC_SUCCESS;
    } catch (...) {
        return PETSC_ERR_LIB;
    }
}
PetscErrorCode apply_blocks(PC pc, Vec rhs, Vec solution) noexcept {
    ColumnBlocks* context = nullptr;
    PetscCall(PCShellGetContext(pc, &context));
    try {
        PetscCall(VecCopy(rhs, solution));
        PetscScalar* values = nullptr;
        PetscCall(VecGetArray(solution, &values));
        bool success = false;
        if (context->dofs.empty()) {
            success = context->blocks.solve(values);
        } else {
            for (std::size_t i = 0; i < context->dofs.size(); ++i)
                context->work[i] = values[context->dofs[i]];
            success = context->blocks.solve(context->work.data());
            for (std::size_t i = 0; i < context->dofs.size(); ++i)
                values[context->dofs[i]] = context->work[i];
        }
        PetscCall(VecRestoreArray(solution, &values));
        return success ? PETSC_SUCCESS : PETSC_ERR_LIB;
    } catch (...) {
        return PETSC_ERR_LIB;
    }
}
PetscErrorCode destroy_blocks(PC pc) noexcept {
    ColumnBlocks* context = nullptr;
    PetscCall(PCShellGetContext(pc, &context));
    delete context;
    return PETSC_SUCCESS;
}

struct SetupData {
    std::shared_ptr<Metadata> hierarchy;
    Mat fine = nullptr;
    ColaggOptions options;
    double setup_seconds = 0, factor_seconds = 0, coarse_seconds = 0;
    std::shared_ptr<std::optional<double>> factor_rss = std::make_shared<std::optional<double>>();
    Clock::time_point coarse_start;
    Vector active_rhs;
    int smooth_phase = 0;
};
// PCMG borrows its finest RHS without a reference until PCApply returns. On
// a nested callback error PETSc 3.26 returns before clearing that pointer. Keep
// one reference across the V-cycle and transfer it to MG on the failure path,
// so PCReset can release the borrowed pointer safely through public APIs.
PetscErrorCode finest_pre(KSP, Vec b, Vec, void* pointer) noexcept {
    auto& state = *static_cast<SetupData*>(pointer);
    if (state.smooth_phase == 0) {
        PetscCall(PetscObjectReference(reinterpret_cast<PetscObject>(b)));
        state.active_rhs.value = b;
    }
    ++state.smooth_phase;
    return PETSC_SUCCESS;
}
PetscErrorCode finest_post(KSP, Vec, Vec, void* pointer) noexcept {
    auto& state = *static_cast<SetupData*>(pointer);
    if (state.smooth_phase == 2) {
        PetscCall(VecDestroy(&state.active_rhs.value));
        state.smooth_phase = 0;
    }
    return PETSC_SUCCESS;
}

PetscErrorCode coarse_pre(KSP, Vec, Vec, void* pointer) noexcept {
    static_cast<SetupData*>(pointer)->coarse_start = Clock::now();
    return PETSC_SUCCESS;
}
PetscErrorCode coarse_post(KSP, Vec, Vec, void* pointer) noexcept {
    auto& state = *static_cast<SetupData*>(pointer);
    state.coarse_seconds += elapsed(state.coarse_start);
    return PETSC_SUCCESS;
}

void dimensions(Mat a, PetscInt rows, PetscInt columns, const char* field) {
    require(a != nullptr, field);
    PetscInt m = 0, n = 0;
    check(MatGetSize(a, &m, &n), field);
    require(m == rows && n == columns, field);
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
    const auto start = Clock::now();
    validate_inputs(A_q1, maps, xyz, constraints, options);
    ColaggHierarchy h;
    check(MatGetSize(A_q1, &h.n_q1, nullptr), "A_q1 order");
    auto metadata = std::make_shared<Metadata>();
    metadata->maps = maps;
    metadata->xyz = xyz;
    metadata->constraints = constraints;
    metadata->options = options;
    check(PetscObjectReference(reinterpret_cast<PetscObject>(A_q1)), "A_q1 retention");
    metadata->q1.value = A_q1;
    const std::set<PetscInt> pinned(constraints.essential_dofs.begin(),
                                    constraints.essential_dofs.end());
    std::map<std::pair<int, int>, Aggregate> groups;
    for (std::size_t node = 0; node < xyz.x.size(); ++node)
        groups[{maps.column_id[node], maps.layer_lo[node]}].nodes.push_back(node);
    SparseRows p1(static_cast<std::size_t>(h.n_q1));
    std::vector<PetscInt> modal_pins;
    int previous_column = -1;
    for (auto& [key, group] : groups) {
        if (key.first != previous_column) {
            metadata->column_offsets.push_back(h.n_colagg);
            previous_column = key.first;
        }
        auto& nodes = group.nodes;
        std::sort(nodes.begin(), nodes.end(), [&](auto a, auto b) { return xyz.z[a] < xyz.z[b]; });
        group.first = h.n_colagg;
        const std::size_t rows = 3 * nodes.size();
        std::array<int, 3> free{};
        double zc = 0;
        for (const auto node : nodes) {
            zc += xyz.z[node] / static_cast<double>(nodes.size());
            for (int c = 0; c < 3; ++c)
                if (!pinned.contains(static_cast<PetscInt>(3 * node + static_cast<std::size_t>(c))))
                    ++free[static_cast<std::size_t>(c)];
        }
        std::vector<int> selected;
        for (int c = 0; c < 3; ++c)
            if (free[static_cast<std::size_t>(c)] > 0)
                selected.push_back(c);
        if (free[1] >= 2)
            selected.push_back(3);
        if (free[0] >= 2)
            selected.push_back(4);
        if (selected.size() == 3)
            ++h.n_rank3_aggregates_p1;
        if (!selected.empty()) {
            std::vector<double> trials(rows * selected.size(), 0.);
            for (std::size_t j = 0; j < selected.size(); ++j)
                for (std::size_t n = 0; n < nodes.size(); ++n) {
                    const int mode = selected[j], c = mode < 3 ? mode : mode == 3 ? 1 : 0;
                    if (!pinned.contains(
                            static_cast<PetscInt>(3 * nodes[n] + static_cast<std::size_t>(c))))
                        trials[j * rows + 3 * n + static_cast<std::size_t>(c)] =
                            mode < 3 ? 1 : (mode == 3 ? -1 : 1) * (xyz.z[nodes[n]] - zc);
                }
            const auto q = orthonormalize(std::move(trials), rows, selected.size());
            for (std::size_t n = 0; n < nodes.size(); ++n)
                for (std::size_t c = 0; c < 3; ++c) {
                    const auto row = static_cast<PetscInt>(3 * nodes[n] + c);
                    if (pinned.contains(row))
                        continue;
                    for (std::size_t j = 0; j < selected.size(); ++j)
                        p1[static_cast<std::size_t>(row)].emplace_back(
                            h.n_colagg + static_cast<PetscInt>(j), q[j * rows + 3 * n + c]);
                }
            h.n_colagg += static_cast<PetscInt>(selected.size());
        }
        // Injection order is component, then physical z within the aggregate.
        for (std::size_t c = 0; c < 3; ++c)
            for (const auto node : nodes) {
                const auto row = static_cast<PetscInt>(3 * node + c);
                if (pinned.contains(row)) {
                    p1[static_cast<std::size_t>(row)].emplace_back(h.n_colagg, 1.);
                    modal_pins.push_back(h.n_colagg++);
                }
            }
        group.count = h.n_colagg - group.first;
    }
    metadata->column_offsets.push_back(h.n_colagg);
    auto owned_p1 = sparse_matrix(std::move(p1), h.n_colagg);
    h.P1 = std::exchange(owned_p1.value, nullptr);
    galerkin(A_q1, h.P1, &h.A1);
    check(MatSetBlockSize(h.A1, 1), "A1 modal block size");
    if (options.three_level) {
        h.n_coarse = h.n_colagg;
    } else {
        const auto xs = sorted_axis(xyz.x, coordinate_tolerance(xyz.x));
        const auto ys = sorted_axis(xyz.y, coordinate_tolerance(xyz.y));
        const auto zs = sorted_axis(xyz.z, coordinate_tolerance(xyz.z));
        const int nx = static_cast<int>(xs.size());
        using Block = std::array<int, 3>;
        std::map<Block, std::vector<Aggregate*>> blocks;
        for (auto& [key, group] : groups)
            blocks[{(key.first % nx) / options.inplane_m,
                    (key.first / nx) / options.inplane_n,
                    key.second}]
                .push_back(&group);
        const auto modes = nodal_modes(xyz);
        std::array<std::vector<double>, 6> modal;
        for (std::size_t mode = 0; mode < 6; ++mode) {
            modal[mode].resize(static_cast<std::size_t>(h.n_colagg));
            Vector fine, coarse;
            check(MatCreateVecs(h.P1, coarse.out(), fine.out()), "modal RBM vectors");
            PetscScalar* data = nullptr;
            check(VecGetArray(fine, &data), "modal RBM input");
            std::copy(modes[mode].begin(), modes[mode].end(), data);
            for (const auto pin : constraints.essential_dofs)
                data[pin] = 0;
            check(VecRestoreArray(fine, &data), "modal RBM restore");
            check(MatMultTranspose(h.P1, fine, coarse), "exact nodal RBM coordinates");
            const PetscScalar* read = nullptr;
            check(VecGetArrayRead(coarse, &read), "modal RBM read");
            std::copy(read, read + h.n_colagg, modal[mode].begin());
            check(VecRestoreArrayRead(coarse, &read), "modal RBM read restore");
        }
        std::vector<std::array<int, 3>> lattice(xyz.x.size());
        for (std::size_t node = 0; node < xyz.x.size(); ++node)
            lattice[node] = {
                static_cast<int>(axis_index(xs, xyz.x[node], coordinate_tolerance(xyz.x))),
                static_cast<int>(axis_index(ys, xyz.y[node], coordinate_tolerance(xyz.y))),
                static_cast<int>(axis_index(zs, xyz.z[node], coordinate_tolerance(xyz.z)))};
        SparseRows tentative(static_cast<std::size_t>(h.n_colagg));
        std::vector<double> mask(static_cast<std::size_t>(h.n_colagg), 1.);
        const std::set<PetscInt> essential(modal_pins.begin(), modal_pins.end());
        for (const auto& [key, members] : blocks) {
            const int width = std::min(options.inplane_m, nx - key[0] * options.inplane_m);
            const int height = std::min(options.inplane_n,
                                        static_cast<int>(ys.size()) - key[1] * options.inplane_n);
            const bool multiple_z = members.front()->nodes.size() > 1;
            const int rank = width == 1 && height == 1   ? (multiple_z ? 5 : 3)
                             : width == 1 || height == 1 ? (multiple_z ? 6 : 5)
                                                         : 6;
            if (rank < 6)
                ++h.n_rank_deficient_aggregates_p2;
            std::vector<PetscInt> rows, injections;
            std::vector<std::size_t> nodes, fully_free;
            bool blocked = false;
            for (const auto* group : members) {
                for (PetscInt row = group->first; row < group->first + group->count; ++row) {
                    if (essential.contains(row))
                        injections.push_back(row);
                    else
                        rows.push_back(row);
                }
                for (const auto node : group->nodes) {
                    nodes.push_back(node);
                    if (!pinned.contains(static_cast<PetscInt>(3 * node)) &&
                        !pinned.contains(static_cast<PetscInt>(3 * node + 1)) &&
                        !pinned.contains(static_cast<PetscInt>(3 * node + 2)))
                        fully_free.push_back(node);
                    for (const auto pin : constraints.essential_dofs) {
                        const auto& a = lattice[node];
                        const auto& b = lattice[static_cast<std::size_t>(pin / 3)];
                        if (std::abs(a[0] - b[0]) <= 1 && std::abs(a[1] - b[1]) <= 1 &&
                            std::abs(a[2] - b[2]) <= 1)
                            blocked = true;
                    }
                }
            }
            require(!rows.empty() && !fully_free.empty(), "QR P2 insufficient fully free nodes");
            if (rank >= 5)
                require(fully_free.size() >= 2, "QR P2 requires two fully free points");
            if (rank == 6) {
                bool noncollinear = false;
                const auto& a = lattice[fully_free[0]];
                const auto& b = lattice[fully_free[1]];
                for (const auto node : fully_free) {
                    const auto& c = lattice[node];
                    for (int d = 0; d < 3; ++d) {
                        const int e = (d + 1) % 3;
                        noncollinear |= static_cast<std::int64_t>(b[d] - a[d]) * (c[e] - a[e]) !=
                                        static_cast<std::int64_t>(b[e] - a[e]) * (c[d] - a[d]);
                    }
                }
                require(noncollinear, "QR P2 requires three noncollinear fully free points");
            }
            std::array<double, 3> center{};
            for (const auto node : nodes) {
                center[0] += xyz.x[node] / static_cast<double>(nodes.size());
                center[1] += xyz.y[node] / static_cast<double>(nodes.size());
                center[2] += xyz.z[node] / static_cast<double>(nodes.size());
            }
            std::vector<int> selected{0, 1, 2};
            if (rank == 6)
                selected = {0, 1, 2, 3, 4, 5};
            else if (rank == 5) {
                if (multiple_z)
                    selected = {0, 1, 2, 3, 4};
                else if (width == 1)
                    selected = {0, 1, 2, 3, 5};
                else
                    selected = {0, 1, 2, 4, 5};
            }
            std::vector<double> trials(rows.size() * selected.size());
            for (std::size_t i = 0; i < rows.size(); ++i) {
                const auto r = static_cast<std::size_t>(rows[i]);
                std::array<double, 6> b{};
                for (std::size_t j = 0; j < 6; ++j)
                    b[j] = modal[j][r];
                b[3] += center[2] * b[1] - center[1] * b[2];
                b[4] += -center[2] * b[0] + center[0] * b[2];
                b[5] += center[1] * b[0] - center[0] * b[1];
                for (std::size_t j = 0; j < selected.size(); ++j)
                    trials[j * rows.size() + i] = b[static_cast<std::size_t>(selected[j])];
            }
            const auto q = orthonormalize(std::move(trials), rows.size(), selected.size());
            for (std::size_t i = 0; i < rows.size(); ++i) {
                for (std::size_t j = 0; j < selected.size(); ++j)
                    tentative[static_cast<std::size_t>(rows[i])].emplace_back(
                        h.n_coarse + static_cast<PetscInt>(j), q[j * rows.size() + i]);
                if (blocked)
                    mask[static_cast<std::size_t>(rows[i])] = 0;
            }
            h.n_coarse += rank;
            for (const auto row : injections) {
                tentative[static_cast<std::size_t>(row)].emplace_back(h.n_coarse++, 1.);
                if (blocked)
                    mask[static_cast<std::size_t>(row)] = 0;
            }
        }
        auto t = sparse_matrix(std::move(tentative), h.n_coarse);
        if (options.smoothed_inplane) {
            const double omega = 4 / (3 * damping_radius(h.A1));
            Matrix y, coordinates, projection;
            check(MatMatMult(h.A1, t, MAT_INITIAL_MATRIX, PETSC_DEFAULT, y.out()), "A1 tentative");
            Vector diagonal, screening;
            check(MatCreateVecs(h.A1, diagonal.out(), nullptr), "Jacobi diagonal");
            check(VecDuplicate(diagonal, screening.out()), "smoothing mask");
            check(MatGetDiagonal(h.A1, diagonal), "Jacobi diagonal values");
            PetscScalar* values = nullptr;
            check(VecGetArray(diagonal, &values), "Jacobi scaling");
            for (PetscInt i = 0; i < h.n_colagg; ++i)
                values[i] = std::abs(values[i]) > 0 ? 1 / values[i] : 1;
            check(VecRestoreArray(diagonal, &values), "Jacobi scaling restore");
            check(MatDiagonalScale(y, diagonal, nullptr), "Jacobi left scale");
            check(MatTransposeMatMult(t, y, MAT_INITIAL_MATRIX, PETSC_DEFAULT, coordinates.out()),
                  "tentative projection coefficients");
            check(MatMatMult(t, coordinates, MAT_INITIAL_MATRIX, PETSC_DEFAULT, projection.out()),
                  "tentative projection");
            check(MatAXPY(y, -1, projection, DIFFERENT_NONZERO_PATTERN),
                  "orthogonal smoothing increment");
            check(VecGetArray(screening, &values), "screening array");
            std::copy(mask.begin(), mask.end(), values);
            check(VecRestoreArray(screening, &values), "screening restore");
            check(MatDiagonalScale(y, screening, nullptr), "constraint-neighbor block screen");
            check(MatAXPY(t, -omega, y, DIFFERENT_NONZERO_PATTERN), "constrained smoothed P2");
        }
        h.P2 = std::exchange(t.value, nullptr);
        galerkin(h.A1, h.P2, &h.A0);
        check(MatSetBlockSize(h.A0, 1), "A0 modal block size");
    }
    near_nullspace(A_q1, nodal_modes(xyz));
    metadata->hierarchy_seconds = elapsed(start);
    for (Mat a : {h.P1, h.A1, h.P2, h.A0})
        if (a)
            attach(reinterpret_cast<PetscObject>(a), "colagg_hierarchy", metadata);
    return h;
}

void setup_colagg_ksp(KSP ksp,
                      Mat A_fine,
                      const ColaggHierarchy& h,
                      Mat A_q2,
                      Mat P_q2q1,
                      const ColaggOptions& options) {
    const auto start = Clock::now();
    require(ksp != nullptr, "ksp must be non-null");
    require(A_fine != nullptr, "A_fine must be non-null");
    require(!A_q2 || P_q2q1, "P_q2q1 must accompany A_q2");
    require(!P_q2q1 || A_q2, "A_q2 must accompany P_q2q1");
    validate_options(options);
    require(h.P1 && h.A1 && h.n_q1 > 0 && h.n_colagg > 0, "hierarchy is incomplete");
    auto metadata = query<Metadata>(
        reinterpret_cast<PetscObject>(h.P1), "colagg_hierarchy", "hierarchy metadata");
    require(options.three_level == metadata->options.three_level,
            "three_level differs from hierarchy");
    require(options.smoothed_inplane == metadata->options.smoothed_inplane,
            "smoothed_inplane differs from hierarchy");
    require(options.inplane_m == metadata->options.inplane_m, "inplane_m differs from hierarchy");
    require(options.inplane_n == metadata->options.inplane_n, "inplane_n differs from hierarchy");
    require(A_fine == (A_q2 ? A_q2 : metadata->q1.value), "A_fine pointer identity mismatch");
    dimensions(h.P1, h.n_q1, h.n_colagg, "hierarchy P1 dimensions");
    dimensions(h.A1, h.n_colagg, h.n_colagg, "hierarchy A1 dimensions");
    if (options.three_level) {
        require(!h.P2 && !h.A0 && h.n_coarse == h.n_colagg, "hierarchy three_level null pair");
    } else {
        dimensions(h.P2, h.n_colagg, h.n_coarse, "hierarchy P2 dimensions");
        dimensions(h.A0, h.n_coarse, h.n_coarse, "hierarchy A0 dimensions");
    }
    Matrix constrained_transfer, constrained_q1, constrained_a1, constrained_a0;
    if (A_q2) {
        PetscInt n = 0;
        check(MatGetSize(A_q2, &n, nullptr), "A_q2 size");
        dimensions(A_q2, n, n, "A_q2 square");
        dimensions(P_q2q1, n, h.n_q1, "P_q2q1 dimensions");
        // Preserve the caller's geometric interpolation and its six nodal RBMs.
        // The PCMG copy enforces G6 on the six corresponding vertex rows.
        check(MatDuplicate(P_q2q1, MAT_COPY_VALUES, constrained_transfer.out()),
              "G6 transfer copy");
        const std::set<PetscInt> coarse_pins(metadata->constraints.essential_dofs.begin(),
                                             metadata->constraints.essential_dofs.end());
        std::set<PetscInt> fine_pins;
        for (PetscInt row = 0; row < n; ++row) {
            PetscInt count = 0;
            const PetscInt* columns = nullptr;
            const PetscScalar* values = nullptr;
            check(MatGetRow(P_q2q1, row, &count, &columns, &values), "G6 input row");
            PetscInt active = 0, anchor = -1;
            for (PetscInt j = 0; j < count; ++j)
                if (std::abs(values[j]) > 0) {
                    ++active;
                    if (coarse_pins.contains(columns[j]) && std::abs(values[j] - 1) <= 1e-14)
                        anchor = columns[j];
                }
            const bool essential_row = active == 1 && anchor >= 0;
            if (essential_row)
                fine_pins.insert(row);
            for (PetscInt j = 0; j < count; ++j)
                if (coarse_pins.contains(columns[j]) && !essential_row)
                    check(MatSetValue(constrained_transfer, row, columns[j], 0., INSERT_VALUES),
                          "G6 free-to-essential zero");
            check(MatRestoreRow(P_q2q1, row, &count, &columns, &values), "G6 input restore");
        }
        require(fine_pins.size() == 6, "P_q2q1 must inject six essential Q1 vertices");
        check(MatAssemblyBegin(constrained_transfer, MAT_FINAL_ASSEMBLY), "G6 copy assembly");
        check(MatAssemblyEnd(constrained_transfer, MAT_FINAL_ASSEMBLY), "G6 copy assembly");
        const auto q1_modes = nodal_modes(metadata->xyz);
        std::array<std::vector<double>, 6> q2_modes;
        for (std::size_t mode = 0; mode < 6; ++mode) {
            q2_modes[mode].resize(static_cast<std::size_t>(n));
            Vector coarse, fine;
            check(MatCreateVecs(P_q2q1, coarse.out(), fine.out()), "Q2 near-nullspace vectors");
            PetscScalar* values = nullptr;
            check(VecGetArray(coarse, &values), "Q1 geometric mode");
            std::copy(q1_modes[mode].begin(), q1_modes[mode].end(), values);
            check(VecRestoreArray(coarse, &values), "Q1 geometric mode restore");
            check(MatMult(P_q2q1, coarse, fine), "Q2 geometric mode transfer");
            const PetscScalar* read = nullptr;
            check(VecGetArrayRead(fine, &read), "Q2 geometric mode read");
            std::copy(read, read + n, q2_modes[mode].begin());
            check(VecRestoreArrayRead(fine, &read), "Q2 geometric mode restore");
        }
        near_nullspace(A_q2, q2_modes);
        // Elimination and interpolation do not commute. Derive every installed
        // coarse operator from the actual constrained transfer and Q2 operator,
        // retaining the caller's rediscretized hierarchy unchanged for Q1 use.
        galerkin(A_q2, constrained_transfer, constrained_q1.out());
        check(MatSetBlockSize(constrained_q1, 3), "constrained Q1 block size");
        near_nullspace(constrained_q1, q1_modes);
        galerkin(constrained_q1, h.P1, constrained_a1.out());
        if (!options.three_level)
            galerkin(constrained_a1, h.P2, constrained_a0.out());
    }
    const Mat q1 = A_q2 ? constrained_q1.value : metadata->q1.value;
    auto state = std::make_shared<SetupData>();
    state->hierarchy = metadata;
    state->fine = A_fine;
    state->options = options;
    check(KSPSetOperators(ksp, A_fine, A_fine), "fine operator");
    check(KSPSetType(ksp, KSPCG), "CG outer solver");
    check(KSPSetNormType(ksp, KSP_NORM_UNPRECONDITIONED), "unpreconditioned norm");
    check(KSPSetTolerances(ksp, options.rtol, options.atol, PETSC_DEFAULT, options.max_iter),
          "outer tolerances");
    PC mg = nullptr;
    check(KSPGetPC(ksp, &mg), "MG preconditioner");
    check(PCSetType(mg, PCNONE), "clear previous MG contexts");
    check(PCSetType(mg, PCMG), "PCMG type");
    std::vector<Mat> operators, transfers;
    if (!options.three_level) {
        operators.push_back(A_q2 ? constrained_a0.value : h.A0);
        transfers.push_back(h.P2);
    }
    operators.push_back(A_q2 ? constrained_a1.value : h.A1);
    operators.push_back(q1);
    transfers.push_back(h.P1);
    if (A_q2) {
        operators.push_back(A_q2);
        transfers.push_back(constrained_transfer);
    }
    const auto levels = static_cast<PetscInt>(operators.size());
    check(PCMGSetLevels(mg, levels, nullptr), "MG levels");
    check(PCMGSetType(mg, PC_MG_MULTIPLICATIVE), "multiplicative MG");
    check(PCMGSetCycleType(mg, PC_MG_CYCLE_V), "MG V cycle");
    check(PCMGSetGalerkin(mg, PC_MG_GALERKIN_NONE), "explicit Galerkin matrices");
    for (PetscInt level = 0; level < levels; ++level) {
        check(PCMGSetOperators(mg,
                               level,
                               operators[static_cast<std::size_t>(level)],
                               operators[static_cast<std::size_t>(level)]),
              "MG operator");
        if (level == 0)
            continue;
        check(PCMGSetInterpolation(mg, level, transfers[static_cast<std::size_t>(level - 1)]),
              "MG interpolation");
        KSP smoother = nullptr;
        PC pc = nullptr;
        check(PCMGGetSmoother(mg, level, &smoother), "MG smoother");
        check(KSPSetType(smoother, KSPCHEBYSHEV), "Chebyshev smoother");
        check(KSPSetTolerances(
                  smoother, PETSC_DEFAULT, PETSC_DEFAULT, PETSC_DEFAULT, options.chebyshev_degree),
              "Chebyshev degree");
        check(KSPSetNormType(smoother, KSP_NORM_NONE), "smoother norm");
        check(KSPSetConvergenceTest(smoother, KSPConvergedSkip, nullptr, nullptr),
              "smoother convergence");
        // The brief fixes PETSc's default smoothing band [0.1, 1.1] * estimated
        // lambda_max of each preconditioned operator, targeting its upper spectrum.
        // These are estimator-based smoothing bounds, not a certified full spectrum.
        check(KSPChebyshevEstEigSet(smoother, 0, .1, 0, 1.1), "Chebyshev interval");
        check(KSPGetPC(smoother, &pc), "smoother PC");
        if (level == 1) {
            check(PCSetType(pc, PCSHELL), "column shell");
            auto context = operators[static_cast<std::size_t>(level)] == q1
                               ? std::make_unique<ColumnBlocks>(metadata->maps)
                               : std::make_unique<ColumnBlocks>(metadata->column_offsets);
            check(PCShellSetContext(pc, context.get()), "column context");
            check(PCShellSetDestroy(pc, destroy_blocks), "column context destructor");
            (void)context.release();
            check(PCShellSetSetUp(pc, setup_blocks), "column setup callback");
            check(PCShellSetApply(pc, apply_blocks), "column solve callback");
        } else {
            check(PCSetType(pc, PCPBJACOBI), "point-block Jacobi");
        }
    }
    KSP finest = nullptr;
    check(PCMGGetSmoother(mg, levels - 1, &finest), "finest smoother clock context");
    check(KSPSetPreSolve(finest, finest_pre, state.get()), "finest RHS lifetime guard");
    check(KSPSetPostSolve(finest, finest_post, state.get()), "finest RHS lifetime release");
    KSP coarse = nullptr;
    PC lu = nullptr;
    check(PCMGGetCoarseSolve(mg, &coarse), "coarse KSP");
    check(KSPSetType(coarse, KSPPREONLY), "coarse preonly");
    check(KSPGetPC(coarse, &lu), "coarse PC");
    check(PCSetType(lu, PCLU), "coarse LU");
    check(PCFactorSetMatSolverType(lu, MATSOLVERPETSC), "native coarse LU");
    check(PCFactorSetMatOrderingType(lu, MATORDERINGND), "coarse nested dissection");
    check(PCFactorSetShiftType(lu, MAT_SHIFT_NONE), "unshifted coarse LU");
    attach(reinterpret_cast<PetscObject>(ksp), "colagg_setup", state);
    check(KSPSetPreSolve(coarse, coarse_pre, state.get()), "coarse pre-solve clock");
    check(KSPSetPostSolve(coarse, coarse_post, state.get()), "coarse post-solve clock");
    PetscLogDouble rss_before = 0, rss_after = 0;
    const bool have_rss_before =
        PetscMemoryGetCurrentUsage(&rss_before) == PETSC_SUCCESS && rss_before > 0;
    const auto factor_start = Clock::now();
    check(KSPSetUp(coarse), "coarse LU setup");
    PCFailedReason failed = PC_NOERROR;
    check(PCGetFailedReason(lu, &failed), "coarse LU failure status");
    if (failed == PC_FACTOR_STRUCT_ZEROPIVOT || failed == PC_FACTOR_NUMERIC_ZEROPIVOT)
        throw std::runtime_error("zero pivot in coarse LU");
    require(failed == PC_NOERROR, "coarse LU factorization failure");
    state->factor_seconds = elapsed(factor_start);
    if (have_rss_before && PetscMemoryGetCurrentUsage(&rss_after) == PETSC_SUCCESS && rss_after > 0)
        *state->factor_rss = rss_after - rss_before;
    attach(reinterpret_cast<PetscObject>(lu), "colagg_factor_rss_delta", state->factor_rss);
    check(KSPSetUp(ksp), "colagg KSP setup");
    state->setup_seconds = metadata->hierarchy_seconds + elapsed(start) - state->factor_seconds;
}

ColaggSolveRecord solve_colagg(KSP ksp, Vec b, Vec x, Mat A_fine, const ColaggOptions& options) {
    require(ksp && b && x && A_fine, "ksp/b/x/A_fine must be non-null");
    validate_options(options);
    const auto state =
        query<SetupData>(reinterpret_cast<PetscObject>(ksp), "colagg_setup", "ksp setup metadata");
    require(A_fine == state->fine, "A_fine pointer identity mismatch");
    ColaggSolveRecord record;
    record.setup_seconds = state->setup_seconds;
    record.coarse_factor_seconds = state->factor_seconds;
    state->coarse_seconds = 0;
    const auto start = Clock::now();
    const auto solve_error = KSPSolve(ksp, b, x);
    if (solve_error != PETSC_SUCCESS && state->active_rhs.value) {
        // The retained reference now belongs to PCMG's interrupted apply.
        state->active_rhs.value = nullptr;
        state->smooth_phase = 0;
        PC mg = nullptr;
        check(KSPGetPC(ksp, &mg), "failed solve MG cleanup");
        check(PCReset(mg), "failed solve PCMG cleanup");
    }
    check(solve_error, "KSPSolve or nested PCSHELL callback failure");
    record.solve_seconds = elapsed(start);
    record.coarse_solve_seconds = state->coarse_seconds;
    PetscInt iterations = 0;
    check(KSPGetIterationNumber(ksp, &iterations), "CG iterations");
    record.iterations = static_cast<std::uint32_t>(iterations);
    check(KSPGetConvergedReason(ksp, &record.reason), "CG reason");
    Vector residual;
    check(VecDuplicate(b, residual.out()), "true residual vector");
    check(MatMult(A_fine, x, residual), "explicit final residual");
    check(VecAYPX(residual, -1, b), "explicit b-Ax");
    PetscReal bnorm = 0, rnorm = 0, binf = 0, rinf = 0, xinf = 0, anorm = 0;
    check(VecNorm(b, NORM_2, &bnorm), "RHS norm");
    check(VecNorm(residual, NORM_2, &rnorm), "true residual norm");
    record.true_rel_residual = bnorm > 0 ? rnorm / bnorm : rnorm;
    record.converged =
        record.reason > 0 && record.true_rel_residual <= 1e-12 ? PETSC_TRUE : PETSC_FALSE;
    check(VecNorm(b, NORM_INFINITY, &binf), "RHS infinity norm");
    check(VecNorm(x, NORM_INFINITY, &xinf), "solution infinity norm");
    check(VecNorm(residual, NORM_INFINITY, &rinf), "residual infinity norm");
    check(MatNorm(A_fine, NORM_INFINITY, &anorm), "matrix infinity norm");
    const double denominator = anorm * xinf + binf;
    record.omega_inf = denominator > 0 ? rinf / denominator : rinf;
    record.floor_theory = binf > 0 ? std::ldexp(1., -53) * anorm * xinf / binf : 0;
    for (int warmup = 0; warmup < 3; ++warmup)
        check(MatMult(A_fine, x, residual), "WU warmup");
    std::array<double, 20> durations{};
    for (auto& duration : durations) {
        const auto multiply_start = Clock::now();
        check(MatMult(A_fine, x, residual), "WU multiply");
        duration = elapsed(multiply_start);
    }
    std::sort(durations.begin(), durations.end());
    record.wu_seconds = .5 * (durations[9] + durations[10]);
    const double digits = -std::log10(record.true_rel_residual);
    record.wu_per_digit = digits > 0 ? record.solve_seconds / (record.wu_seconds * digits)
                                     : std::numeric_limits<double>::infinity();
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "peak RSS getrusage");
#if defined(__APPLE__)
    record.peak_rss_mib = static_cast<double>(usage.ru_maxrss) / (1024 * 1024);
#else
    record.peak_rss_mib = static_cast<double>(usage.ru_maxrss) / 1024;
#endif
    PC mg = nullptr, lu = nullptr;
    KSP coarse = nullptr;
    Mat a = nullptr, factor = nullptr;
    check(KSPGetPC(ksp, &mg), "coarse statistics MG");
    check(PCMGGetCoarseSolve(mg, &coarse), "coarse statistics KSP");
    check(KSPGetOperators(coarse, &a, nullptr), "coarse statistics operator");
    check(MatGetSize(a, &record.coarse_n, nullptr), "coarse order");
    MatInfo info{};
    check(MatGetInfo(a, MAT_LOCAL, &info), "coarse operator nnz");
    record.coarse_nnz = static_cast<PetscInt>(info.nz_used);
    check(KSPGetPC(coarse, &lu), "coarse factor PC");
    check(PCFactorGetMatrix(lu, &factor), "coarse factor");
    check(MatGetInfo(factor, MAT_LOCAL, &info), "coarse factor nnz");
    record.coarse_factor_nnz = static_cast<PetscInt>(info.nz_used);
    MatSolverType package = nullptr;
    PetscBool sequential = PETSC_FALSE;
    check(PCFactorGetMatSolverType(lu, &package), "coarse factor package");
    check(PetscObjectTypeCompare(reinterpret_cast<PetscObject>(factor), MATSEQAIJ, &sequential),
          "factor type");
    // Preserve the record layout while distinguishing an unavailable formula
    // from a measured zero. Report writers must serialize this as null.
    record.coarse_factor_bytes = std::numeric_limits<double>::quiet_NaN();
    if (sequential && package && std::string(package) == MATSOLVERPETSC) {
        PetscInt n = 0;
        check(MatGetSize(factor, &n, nullptr), "factor order");
        const double order = static_cast<double>(n);
        record.coarse_factor_bytes = info.nz_allocated * (sizeof(PetscScalar) + sizeof(PetscInt)) +
                                     2 * (order + 1) * sizeof(PetscInt) +
                                     order * sizeof(PetscScalar) + 3 * order * sizeof(PetscInt);
    }
    return record;
}

} // namespace chipcae::fem

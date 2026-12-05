#include "chipcae/mesh/cut/cut_stats.hpp"
#include "i5_psf_mesh.hpp"

#ifdef CHIPCAE_ENABLE_HDF5
#include "chipcae/mesh/background/vtkhdf_writer.hpp"

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <hdf5.h>
#include <iterator>
#include <limits>
#include <random>
#include <thread>
#endif

#include <type_traits>

namespace {
using namespace i5_psf;
using chipcae::mesh::cut::CutLayerView;

// Dependent requires expressions are well-formed when a member is absent.
template <class T>
concept HasPsfGid = requires(T v) { v.psf_elem_gid; };
template <class T>
concept HasPsfSide = requires(T v) { v.psf_side; };
template <class T>
concept HasPsfArea = requires(T v) { v.psf_area; };
template <class T>
concept HasPsfCentroid = requires(T v) { v.psf_centroid; };
static_assert(!HasPsfGid<CutLayerView<chipcae::HostSpace>>);
static_assert(!HasPsfGid<CutLayerView<chipcae::DeviceSpace>>);
static_assert(!HasPsfSide<CutLayerView<chipcae::HostSpace>>);
static_assert(!HasPsfSide<CutLayerView<chipcae::DeviceSpace>>);
static_assert(!HasPsfArea<CutLayerView<chipcae::HostSpace>>);
static_assert(!HasPsfArea<CutLayerView<chipcae::DeviceSpace>>);
static_assert(!HasPsfCentroid<CutLayerView<chipcae::HostSpace>>);
static_assert(!HasPsfCentroid<CutLayerView<chipcae::DeviceSpace>>);

// Recurse through nested sequences/maps/optionals; every Real is compared by
// representation, including signed zeros and optional values.
template <class T>
void require_equal(const T& a, const T& b, const std::string& field) {
    if constexpr (std::is_same_v<T, Real>) {
        check(same_bits(a, b), field + ": Real bits differ");
    } else if constexpr (requires { a.has_value(); }) {
        check(a.has_value() == b.has_value(), field + ": optional presence differs");
        if (a)
            require_equal(*a, *b, field);
    } else if constexpr (requires {
                             a.first;
                             a.second;
                         }) {
        require_equal(a.first, b.first, field + ".key");
        require_equal(a.second, b.second, field + ".value");
    } else if constexpr (requires {
                             a.size();
                             a.begin();
                         }) {
        check(a.size() == b.size(), field + ": size differs");
        auto other = b.begin();
        for (const auto& item : a)
            require_equal(item, *other++, field);
    } else {
        check(a == b, field + ": value differs");
    }
}

void non_psf_equal(const CutLayerArrays& a, const CutLayerArrays& b) {
#define SAME(field) require_equal(a.field, b.field, "non-psf " #field)
    SAME(cut_elem);
    SAME(sub_off);
    SAME(sub_attribute);
    SAME(sub_volfrac);
    SAME(vq_off);
    SAME(bq_off);
    SAME(vq_xi);
    SAME(bq_xi);
    SAME(bq_n);
    SAME(vq_w);
    SAME(bq_w);
    SAME(bq_bdr_attr);
    SAME(gp_elem_gid);
    SAME(gp_face);
    SAME(gp_face_gid);
    SAME(gp_face_minus);
    SAME(gp_face_plus);
    SAME(gp_owner_rank);
    SAME(face_sets);
    SAME(eb_points);
    SAME(eb_xi);
    SAME(eb_normals);
    SAME(eb_parent_elem);
    SAME(sq_off);
    SAME(sq_side);
    SAME(sq_xi);
    SAME(sq_w);
    SAME(void_attribute);
    SAME(cut_elem_gid);
    SAME(void_elem);
    SAME(small_subs);
    SAME(exterior_area_vector);
#undef SAME
    check(a.level_sets.size() == b.level_sets.size(), "non-psf level set count");
    for (std::size_t i = 0; i < a.level_sets.size(); ++i) {
        require_equal(a.level_sets[i].body, b.level_sets[i].body, "level set body");
        require_equal(a.level_sets[i].phi, b.level_sets[i].phi, "level set phi");
    }
    check(a.polyhedra.has_value() == b.polyhedra.has_value(), "non-psf polyhedra presence");
    if (a.polyhedra) {
#define SAME_POLY(field) require_equal(a.polyhedra->field, b.polyhedra->field, "polyhedra " #field)
        SAME_POLY(points);
        SAME_POLY(point_xi);
        SAME_POLY(point_parent_elem);
        SAME_POLY(face_conn);
        SAME_POLY(face_off);
        SAME_POLY(poly_faces);
        SAME_POLY(poly_off);
        SAME_POLY(parent_elem_gid);
        SAME_POLY(body);
        SAME_POLY(layer_id);
        SAME_POLY(material_id);
        SAME_POLY(cell_kind);
        SAME_POLY(volume);
        SAME_POLY(volfrac_ref);
#undef SAME_POLY
    }
}

void stats_equal(const chipcae::mesh::cut::CutStats& a, const chipcae::mesh::cut::CutStats& b) {
#define SAME(field) require_equal(a.field, b.field, "CutStats " #field)
    SAME(total_cells);
    SAME(full_cells);
    SAME(cut_cells);
    SAME(sub_cells);
    SAME(void_cells);
    SAME(small_subs_recorded);
    SAME(small_vf_cumulative);
    SAME(min_sub_volfrac);
    SAME(solid_volume);
    SAME(body_volume);
    SAME(max_vq_relative_error);
#undef SAME
}

#ifdef CHIPCAE_ENABLE_HDF5
namespace fs = std::filesystem;
struct TempDir {
    fs::path path;
    TempDir() {
        std::random_device random;
        for (int attempt = 0; attempt < 100; ++attempt) {
            const auto candidate =
                fs::temp_directory_path() /
                ("chipcae-i5-psf-" + std::to_string(random()) + "-" + std::to_string(random()));
            if (fs::create_directory(candidate)) {
                path = candidate;
                return;
            }
        }
        throw std::runtime_error("cannot create unique temporary directory");
    }
    ~TempDir() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

struct H5 {
    hid_t id;
    herr_t (*close)(hid_t);
    H5(hid_t handle, herr_t (*closer)(hid_t)) : id(handle), close(closer) {
        check(id >= 0, "HDF5 open/create failed");
    }
    ~H5() { close(id); }
    H5(const H5&) = delete;
    H5& operator=(const H5&) = delete;
};

std::vector<char> bytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    check(file.good(), "cannot open output " + path.string());
    std::vector<char> result{std::istreambuf_iterator<char>(file),
                             std::istreambuf_iterator<char>()};
    check(!file.bad() && !result.empty(), "empty/unreadable output " + path.string());
    return result;
}

struct Objects {
    std::vector<std::string> datasets;
    std::map<std::string, std::array<std::time_t, 4>> times;
};

#if H5_VERSION_GE(1, 12, 0)
using ObjectInfo = H5O_info2_t;
#else
using ObjectInfo = H5O_info_t;
#endif

herr_t visit(hid_t, const char* name, const ObjectInfo* info, void* context) {
    // Do not propagate C++ exceptions through the C callback.
    try {
        auto& objects = *static_cast<Objects*>(context);
        if (info->type == H5O_TYPE_DATASET)
            objects.datasets.emplace_back(name);
#if H5_VERSION_GE(1, 12, 0)
        objects.times[name] = {info->atime, info->mtime, info->ctime, info->btime};
#else
        objects.times[name] = {info->atime, info->mtime, info->ctime, 0};
#endif
        return 0;
    } catch (...) {
        return -1;
    }
}

Objects objects(hid_t file) {
    Objects result;
#if H5_VERSION_GE(1, 12, 0)
    const auto status =
        H5Ovisit3(file, H5_INDEX_NAME, H5_ITER_INC, visit, &result, H5O_INFO_BASIC | H5O_INFO_TIME);
#else
    const auto status = H5Ovisit(file, H5_INDEX_NAME, H5_ITER_INC, visit, &result);
#endif
    check(status >= 0, "HDF5 complete object traversal");
    return result;
}

void datasets_equal(const fs::path& first, const fs::path& second) {
    H5 a(H5Fopen(first.string().c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    H5 b(H5Fopen(second.string().c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    const auto paths = objects(a.id).datasets;
    check(paths == objects(b.id).datasets, "HDF5 complete dataset path sets differ");
    check(!paths.empty(), "HDF5 comparison must exercise datasets");
    for (const auto& path : paths) {
        H5 da(H5Dopen2(a.id, path.c_str(), H5P_DEFAULT), H5Dclose);
        H5 db(H5Dopen2(b.id, path.c_str(), H5P_DEFAULT), H5Dclose);
        H5 ta(H5Dget_type(da.id), H5Tclose), tb(H5Dget_type(db.id), H5Tclose);
        check(H5Tequal(ta.id, tb.id) > 0, path + ": datatypes differ");
        H5 sa(H5Dget_space(da.id), H5Sclose), sb(H5Dget_space(db.id), H5Sclose);
        check(H5Sextent_equal(sa.id, sb.id) > 0, path + ": ranks/dimensions differ");
        const auto count = H5Sget_simple_extent_npoints(sa.id);
        check(count >= 0, path + ": invalid dataspace");
        if (count == 0)
            continue; // Empty datasets still had their paths, types and shapes checked.
        if (H5Tis_variable_str(ta.id) > 0) {
            std::vector<char*> va(static_cast<std::size_t>(count), nullptr), vb(va.size(), nullptr);
            const auto ra = H5Dread(da.id, ta.id, H5S_ALL, H5S_ALL, H5P_DEFAULT, va.data());
            const auto rb = H5Dread(db.id, tb.id, H5S_ALL, H5S_ALL, H5P_DEFAULT, vb.data());
            bool match = ra >= 0 && rb >= 0;
            for (std::size_t i = 0; i < va.size() && match; ++i)
                match = va[i] && vb[i] ? std::string(va[i]) == vb[i] : va[i] == vb[i];
            const auto reclaim_a = H5Dvlen_reclaim(ta.id, sa.id, H5P_DEFAULT, va.data());
            const auto reclaim_b = H5Dvlen_reclaim(tb.id, sb.id, H5P_DEFAULT, vb.data());
            check(match && reclaim_a >= 0 && reclaim_b >= 0, path + ": string values differ");
        } else {
            check(H5Tdetect_class(ta.id, H5T_VLEN) == 0,
                  path + ": unsupported non-string variable length dataset");
            const auto width = H5Tget_size(ta.id);
            check(width > 0 && static_cast<hsize_t>(count) <=
                                   std::numeric_limits<std::size_t>::max() / width,
                  path + ": invalid dataset byte count");
            std::vector<unsigned char> va(static_cast<std::size_t>(count) * width), vb(va.size());
            check(H5Dread(da.id, ta.id, H5S_ALL, H5S_ALL, H5P_DEFAULT, va.data()) >= 0 &&
                      H5Dread(db.id, tb.id, H5S_ALL, H5S_ALL, H5P_DEFAULT, vb.data()) >= 0,
                  path + ": dataset read failed");
            check(va == vb, path + ": raw values differ (zero tolerance)");
        }
    }
}

void compare_outputs(const fs::path& baseline,
                     const fs::path& repeat,
                     const fs::path& cleared,
                     const fs::path& fabricated) {
    const auto original = bytes(baseline), repeated = bytes(repeat);
    const auto empty = bytes(cleared), fake = bytes(fabricated);
    if (original == repeated) {
        check(original == empty && original == fake,
              "R4(c): stable baseline but psf variant changes output bytes");
        std::cout << "VTKHDF byte stability confirmed: " << baseline.filename() << '\n';
        return;
    }
    // Only a repeated, identical baseline authorizes the dataset fallback.
    datasets_equal(baseline, repeat);
    H5 a(H5Fopen(baseline.string().c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    H5 b(H5Fopen(repeat.string().c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    const auto times_a = objects(a.id).times, times_b = objects(b.id).times;
    std::size_t timestamp_changes = 0;
    for (const auto& [path, times] : times_a)
        if (const auto found = times_b.find(path); found != times_b.end() && found->second != times)
            ++timestamp_changes;
    const auto difference =
        std::mismatch(original.begin(), original.end(), repeated.begin(), repeated.end());
    std::cout << "VTKHDF repeated-baseline byte instability: " << baseline.filename()
              << " sizes=" << original.size() << ',' << repeated.size()
              << " first_difference=" << std::distance(original.begin(), difference.first)
              << " object_timestamp_changes=" << timestamp_changes
              << "; complete datasets identical; using dataset fallback\n";
    datasets_equal(baseline, cleared);
    datasets_equal(baseline, fabricated);
}

void writer_equal(const Synthetic& s,
                  const CutLayerArrays& cleared,
                  const CutLayerArrays& fabricated,
                  const chipcae::Communicator& comm) {
    TempDir temp;
    const auto write = [&](const char* name, const CutLayerArrays& cut) {
        const auto files = value(chipcae::mesh::write_vtkhdf(temp.path / name, s.mesh, &cut, comm));
        check(!files.grid.empty() && !files.embedded_boundary.empty(),
              "R4(c): require grid and embedded-boundary outputs");
        (void)bytes(files.grid);
        (void)bytes(files.embedded_boundary);
        return files;
    };
    const auto baseline = write("baseline", s.cut);
    // Cross HDF5's one-second metadata timestamp resolution deliberately, so
    // byte-stability assessment does not depend on running within one second.
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    const auto repeat = write("baseline-repeat", s.cut);
    const auto empty = write("cleared", cleared);
    const auto fake = write("fabricated", fabricated);
    compare_outputs(baseline.grid, repeat.grid, empty.grid, fake.grid);
    compare_outputs(baseline.embedded_boundary,
                    repeat.embedded_boundary,
                    empty.embedded_boundary,
                    fake.embedded_boundary);
}
#endif

void run(const chipcae::Communicator& comm) {
    check(comm.size() == 1, "hostonly requires communicator size one");
    const auto s = synthetic();
    check(s.cut.polyhedra.has_value(), "exercise present optional polyhedra");
    auto cleared = s.cut, fabricated = s.cut;
    clear_psf(cleared);
    psf_shape(cleared, 0);
    for (auto& area : fabricated.psf_area)
        area *= 3;
    for (auto& side : fabricated.psf_side)
        side = (side + 1) % 6;
    fabricated.psf_elem_gid[0].insert(fabricated.psf_elem_gid[0].end(), {900, 902});
    fabricated.psf_elem_gid[1].insert(fabricated.psf_elem_gid[1].end(), {901, 903});
    fabricated.psf_side.insert(fabricated.psf_side.end(), {2, 5});
    fabricated.psf_area.insert(fabricated.psf_area.end(), {1.25, 2.75});
    fabricated.psf_centroid.insert(fabricated.psf_centroid.end(), {{9, 8, 7}, {-3, -4, -5}});
    psf_shape(fabricated, 8);
    non_psf_equal(s.cut, cleared);
    non_psf_equal(s.cut, fabricated);
    const auto baseline_stats = value(cut_stats(s.mesh, s.cut));
    stats_equal(baseline_stats, value(cut_stats(s.mesh, cleared)));
    stats_equal(baseline_stats, value(cut_stats(s.mesh, fabricated)));
#ifdef CHIPCAE_ENABLE_HDF5
    writer_equal(s, cleared, fabricated, comm);
#endif
}
} // namespace

int main(int argc, char** argv) {
    i5_psf::MpiGuard mpi(argc, argv);
    i5_psf::Runtime runtime;
    try {
        run(runtime.comm);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "rank=" << runtime.comm.rank() << "/np=" << runtime.comm.size() << ": "
                  << e.what() << '\n';
        return 1;
    }
}

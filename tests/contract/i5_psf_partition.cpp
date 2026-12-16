#include "chipcae/mesh/background/mfem_adapter.hpp"
#include "i5_psf_mesh.hpp"

#include <algorithm>

namespace {
using namespace i5_psf;

std::vector<Local> expected_sides(int np, int rank) {
    std::vector<Local> formula;
    for (Local side = 0; side < 6; ++side)
        if (1 % np == rank || (2 + side) % np == rank)
            formula.push_back(side);
    const std::map<int, std::vector<std::vector<Local>>> tables{
        {1, {{0, 1, 2, 3, 4, 5}}},
        {2, {{0, 2, 4}, {0, 1, 2, 3, 4, 5}}},
        {4, {{2}, {0, 1, 2, 3, 4, 5}, {0, 4}, {1, 5}}}};
    if (const auto table = tables.find(np); table != tables.end()) {
        const auto& literal = table->second.at(static_cast<std::size_t>(rank));
        check(formula == literal, "R3: hand-derived partition table agrees with formula");
        return literal;
    }
    return formula;
}

void discriminate(int np) {
    bool differs0 = false, differs1 = false;
    // No added communication: inspect every hypothetical rank locally.
    for (int rank = 0; rank < np; ++rank) {
        const auto correct = expected_sides(np, rank);
        std::vector<Local> one_sided0, one_sided1;
        for (Local side = 0; side < 6; ++side) {
            if (1 % np == rank)
                one_sided0.push_back(side);
            if ((2 + side) % np == rank)
                one_sided1.push_back(side);
        }
        differs0 |= correct != one_sided0;
        differs1 |= correct != one_sided1;
    }
    check(np == 1 || (differs0 && differs1), "R3: fixture detects both one-sided ownership rules");
}

void no_gp(const CutLayerArrays& cut) {
    check(cut.gp_elem_gid[0].empty() && cut.gp_elem_gid[1].empty() && cut.gp_face.empty() &&
              cut.gp_face_gid.empty() && cut.gp_face_minus.empty() && cut.gp_face_plus.empty() &&
              cut.gp_owner_rank.empty(),
          "R1: all GP arrays must be empty; no preparation or backfill");
}

void cut_owner(const CutLayerArrays& cut, int np, int rank) {
    check(cut.cut_elem_gid == (rank == 1 % np ? std::vector<Index>{100} : std::vector<Index>{}),
          "R2(d): cut gid 100 belongs only to rank 1%np");
}

void run(const chipcae::Communicator& comm) {
    const int np = comm.size(), rank = comm.rank();
    discriminate(np);
    auto [mesh, global] = synthetic();
    // Mutable finalization fills GP records. Clear the test copy explicitly so
    // GP backfill requirements cannot hide a psf localization defect.
    for (auto& gids : global.gp_elem_gid)
        gids.clear();
    global.gp_face.clear();
    global.gp_face_gid.clear();
    global.gp_face_minus.clear();
    global.gp_face_plus.clear();
    global.gp_owner_rank.clear();
    no_gp(global);
    for (std::size_t k = 0; k < mesh.partitioning.size(); ++k)
        mesh.partitioning[k] = static_cast<Local>((k + 1) % static_cast<std::size_t>(np));
    // Preserve create/local_cut errors verbatim; never adjust the partition table.
    auto adapter = value(chipcae::mesh::MfemAdapter::create(mesh, comm));
    const auto local = value(adapter.local_cut(global));
    const auto expected = expected_sides(np, rank);
    psf_shape(local, expected.size());
    ordered(local);
    for (Local side = 0; side < 6; ++side) {
        const auto count = std::count(local.psf_side.begin(), local.psf_side.end(), side);
        const bool retained = std::find(expected.begin(), expected.end(), side) != expected.end();
        check(
            count == (retained ? 1 : 0),
            std::string(retained ? "R2(a): expected exactly one side=" : "R2(c): excluded side=") +
                std::to_string(side) + " occurrences=" + std::to_string(count));
    }
    check(local.psf_side == expected, "R2(a): exact side sequence in global relative order");
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto side = static_cast<std::size_t>(expected[i]);
        check(local.psf_elem_gid[0][i] == 100 && local.psf_elem_gid[1][i] == 200 + expected[i],
              "R2(a,e): tuple uses unchanged global gids");
        check(same_bits(local.psf_area[i], global.psf_area[side]), "R2(b): bitwise area copy");
        for (int d = 0; d < 3; ++d)
            check(same_bits(local.psf_centroid[i][d], global.psf_centroid[side][d]),
                  "R2(b): bitwise centroid copy");
    }
    cut_owner(local, np, rank);
    no_gp(local);
    auto cleared = global;
    clear_psf(cleared);
    psf_shape(cleared, 0);
    const auto empty = value(adapter.local_cut(cleared));
    psf_shape(empty, 0);
    cut_owner(empty, np, rank);
    no_gp(empty);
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

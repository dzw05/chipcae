// fvm-elastic-api/1.0 fixture driver: reads <case>/input.txt, calls
// chipcae::solvers::fvm::solve_elastic (public header only), prints one JSON
// object per case. Build against main 8a182e1 sources (#207 + #221; contract §8).
#include "chipcae/solvers/fvm/elastic.hpp"

#include <cstdio>
#include <fstream>
#include <iostream>
#include <petscsys.h>
#include <sstream>

using namespace chipcae::solvers::fvm;
namespace {
void read_case(const std::string& file, ElasticMesh& m, ElasticProblem& p) {
    std::ifstream in(file);
    if (!in)
        throw std::runtime_error("cannot open " + file);
    std::size_t nc = 0, nf = 0;
    in >> nc >> nf;
    for (std::size_t c = 0; c < nc; ++c) {
        double v;
        std::array<double, 3> x{};
        std::int64_t gid;
        int layer, rank;
        std::array<double, 36> C{};
        std::array<double, 3> a{};
        double dT;
        in >> v >> x[0] >> x[1] >> x[2] >> gid >> layer >> rank;
        for (auto& q : C)
            in >> q;
        in >> a[0] >> a[1] >> a[2] >> dT;
        m.volume.push_back(v);
        m.centroid.push_back(x);
        m.gid.push_back(gid);
        m.layer.push_back(layer);
        m.rank.push_back(rank);
        p.C.push_back(C);
        p.alpha.push_back(a);
        p.dT.push_back(dT);
    }
    for (std::size_t k = 0; k < nf; ++k) {
        ElasticFace f;
        int emb;
        in >> f.lo >> f.hi >> f.side >> f.area >> f.normal[0] >> f.normal[1] >> f.normal[2] >>
            f.centroid[0] >> f.centroid[1] >> f.centroid[2] >> emb;
        m.faces.push_back(f);
        m.is_embedded.push_back(static_cast<char>(emb));
    }
    std::string support;
    in >> m.z_top >> support >> p.preconditioner >> p.rtol >> p.max_iter;
    p.support =
        support == "Fixed" ? ElasticProblem::Support::Fixed : ElasticProblem::Support::Rigid321;
    std::size_t n;
    in >> n;
    p.fixed_side.resize(n);
    for (auto& s : p.fixed_side)
        in >> s;
    in >> n;
    p.fixed_layer.resize(n);
    for (auto& s : p.fixed_layer)
        in >> s;
    in >> n;
    p.prescribed.resize(n);
    for (auto& b : p.prescribed)
        in >> b.face >> b.U[0] >> b.U[1] >> b.U[2];
    if (!in)
        throw std::runtime_error("malformed " + file);
    // Optional trailer (main 8a182e1 ElasticMesh::is_cut): count then flags; absent = empty.
    std::size_t ncut = 0;
    if (in >> ncut) {
        for (std::size_t c = 0; c < ncut; ++c) {
            int flag;
            in >> flag;
            m.is_cut.push_back(static_cast<char>(flag));
        }
        if (!in)
            throw std::runtime_error("malformed is_cut in " + file);
    }
}
std::string q(const std::string& s) {
    std::string o = "\"";
    for (char c : s)
        o += (c == '"' || c == '\\') ? std::string("\\") + c : std::string(1, c);
    return o + "\"";
}
std::string d(double x) {
    char b[40];
    std::snprintf(b, sizeof b, "%.17g", x);
    return b;
}
template <class A>
std::string vecs(const std::vector<A>& v) {
    std::string o = "[";
    for (std::size_t i = 0; i < v.size(); ++i)
        o += (i ? "," : "") + std::string("[") + d(v[i][0]) + "," + d(v[i][1]) + "," + d(v[i][2]) +
             "]";
    return o + "]";
}
} // namespace
int main(int argc, char** argv) {
    if (PetscInitialize(&argc, &argv, nullptr, nullptr) != PETSC_SUCCESS)
        return 2;
    std::cout << "{\n";
    for (int i = 1; i < argc; ++i) {
        std::string dir = argv[i];
        if (dir.rfind("-", 0) == 0)
            continue;
        ElasticMesh m;
        ElasticProblem p;
        read_case(dir + "/input.txt", m, p);
        auto r = solve_elastic(m, p, PETSC_COMM_WORLD);
        auto name = dir.substr(dir.find_last_of('/') + 1);
        std::cout << (i > 1 ? ",\n" : "") << q(name) << ": {";
        if (!r) {
            std::cout << "\"ok\":false,\"path\":" << q(r.error().path)
                      << ",\"reason\":" << q(r.error().reason) << "}";
            continue;
        }
        const auto& v = r.value();
        std::cout << "\"ok\":true,\"U_cell\":" << vecs(v.U_cell) << ",\"U_face\":" << vecs(v.U_face)
                  << ",\"face_prescribed\":[";
        for (std::size_t k = 0; k < v.face_prescribed.size(); ++k)
            std::cout << (k ? "," : "") << int(v.face_prescribed[k]);
        std::cout << "],\"top_samples\":" << vecs(v.top_samples)
                  << ",\"warpage_pv\":" << d(v.warpage_pv) << ",\"U_mag_max\":" << d(v.U_mag_max)
                  << ",\"iterations\":" << v.iterations << ",\"residual\":" << d(v.residual)
                  << ",\"warpage_method\":" << q(v.warpage_method)
                  << ",\"U_mag_method\":" << q(v.U_mag_method)
                  << ",\"min_dn_ratio\":" << d(v.min_dn_ratio) << ",\"min_dn_gid\":" << v.min_dn_gid
                  << ",\"gradient_corrections\":" << v.gradient_corrections
                  << ",\"max_identity_defect\":" << d(v.max_identity_defect) << "}";
    }
    std::cout << "\n}\n";
    PetscFinalize();
    return 0;
}

#pragma once
#include "chipcae/mesh/background/trace_mapping.hpp"

#include <iosfwd>

namespace chipcae::mesh::trace {
struct Refinement {
    std::uint8_t axes = 0;  // suspected break along x=1, y=2
    std::uint8_t level = 0; // bisect both axes this many times; 255 = local solve
    [[nodiscard]] std::string_view warning() const noexcept {
        return axes ? "建议局部细化（缝宽内至少四格）或局部精算" : "";
    }
};

struct Inplane {
    Real xx, xy, yy, kz; // symmetric; diagnostic only
};

struct Analysis {
    Mapping mapping;
    std::vector<Refinement> refinement; // one entry per cell, same order as material
    // Unique cell ID, ascending. Absent if unresolved or not oblique.
    std::map<std::size_t, Inplane> candidates;
    bool strip_correction = false;
};

// Retains the v1 representation. Opt-in strip resistance requires diag3.
[[nodiscard]] Expected<Analysis> analyze_traces(const StackModel& stack,
                                                const Polyset& polyset,
                                                const std::vector<Column>& columns,
                                                const std::map<std::string, Real>& conductivity,
                                                const Grid& grid,
                                                Kind kind,
                                                std::string_view raw_layout,
                                                bool strip_correction = false);

// N1 solve input up to (but excluding) bottom_K. Append BCs, sources and dies.
[[nodiscard]] Expected<bool> write_n1_mapping(std::ostream& output, const Mapping& mapping);

// Archive with solver input plus diagnostics. No experimental tensor enters this stream.
struct Field {
    Kind kind;
    std::string signature;
    Grid grid;
    std::vector<std::array<Real, 3>> materials;
    std::vector<std::uint32_t> material;
    std::vector<Refinement> refinement;
    std::vector<std::uint8_t> through, direction, unconfirmed;
    bool strip_correction;
};
[[nodiscard]] Expected<bool> write_field(std::ostream& output, const Analysis& analysis);
[[nodiscard]] Expected<Field> read_field(std::istream& input);
} // namespace chipcae::mesh::trace

#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>
namespace chipcae::coupling {
// All cell fields use native (i*ny+j)*nz+k; axes and tensor components retain xyz.
struct TraceArrays {
    std::vector<double> x, y, z, conductivity, layer_volume, fraction, vertical_fraction;
    std::vector<std::uint32_t> material;
    std::vector<std::uint8_t> through, direction, unconfirmed;
};
// Throws std::runtime_error with field context on malformed metadata or binary input.
// nx,ny,nz are the receiving grid dimensions. No partial result is returned.
TraceArrays read_trace_evidence(const std::filesystem::path& evidence,
                                std::array<std::size_t, 3> cells);
} // namespace chipcae::coupling

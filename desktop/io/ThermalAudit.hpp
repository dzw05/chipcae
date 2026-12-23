#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <vector>
#include <vtkCellData.h>
#include <vtkDoubleArray.h>
#include <vtkLongLongArray.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkSmartPointer.h>
#include <vtkUnstructuredGrid.h>

namespace chipcae::desktop::detail {
// Adapter for the existing structured thermal audit, in its native x/y/z cell order.
inline vtkSmartPointer<vtkUnstructuredGrid> thermalAudit(const QJsonObject& audit) {
    const auto check = [](bool ok) {
        if (!ok)
            throw std::runtime_error("invalid structured thermal audit");
    };
    const auto number = [&](QJsonValue value) {
        check(value.isDouble() && std::isfinite(value.toDouble()));
        return value.toDouble();
    };
    check(audit["coordinate_unit"] == "m" &&
          audit["axis_order"].toArray() == QJsonArray{"x", "y", "z"} &&
          audit["cv_id_formula"] == "(i*ny+j)*nz+k");
    std::array<std::vector<double>, 3> axes;
    const std::array<const char*, 3> names{"x", "y", "z"};
    std::size_t cells = 1;
    for (std::size_t d = 0; d < 3; ++d) {
        const auto values = audit["axes"].toObject()[names[d]].toArray();
        check(values.size() >= 2 && values.size() <= 1000001);
        for (auto value : values) {
            const auto x = number(value);
            check(axes[d].empty() || x > axes[d].back());
            axes[d].push_back(x);
        }
        const auto n = axes[d].size() - 1;
        check(cells <= 2000000 / n);
        cells *= n;
    }
    const auto materials = audit["materials_W_mK"].toArray();
    check(!materials.empty());
    for (auto value : materials) {
        const auto k = value.toArray();
        check(k.size() == 3);
        for (auto component : k)
            check(number(component) > 0);
    }
    const auto nx = axes[0].size() - 1, ny = axes[1].size() - 1, nz = axes[2].size() - 1;
    const auto values = [&](const char* name) {
        std::vector<double> result;
        const auto x = audit[name].toArray();
        check(std::size_t(x.size()) == nx);
        for (auto row : x) {
            const auto y = row.toArray();
            check(std::size_t(y.size()) == ny);
            for (auto line : y) {
                const auto z = line.toArray();
                check(std::size_t(z.size()) == nz);
                for (auto v : z)
                    result.push_back(number(v));
            }
        }
        return result;
    };
    const auto temperature = values("temperature_K"), ids = values("cv_id"),
               material = values("material_ids");
    std::size_t peak = 0;
    for (std::size_t c = 0; c < cells; ++c) {
        check(temperature[c] > 0 && ids[c] == double(c) && material[c] >= 0 &&
              material[c] < double(materials.size()) && std::floor(material[c]) == material[c]);
        if (temperature[c] > temperature[peak])
            peak = c;
    }
    const auto receipt = audit["receipt"].toObject();
    check(std::abs(number(receipt["temperature_K"]) - temperature[peak]) <= 1e-10);
    const std::array<std::size_t, 3> index{peak / (ny * nz), peak / nz % ny, peak % nz};
    const auto at = receipt["index_xyz"].toArray(), xyz = receipt["xyz_m"].toArray();
    check(at.size() == 3 && xyz.size() == 3);
    for (std::size_t d = 0; d < 3; ++d) {
        check(number(at[qsizetype(d)]) == double(index[d]));
        check(std::abs(number(xyz[qsizetype(d)]) -
                       std::midpoint(axes[d][index[d]], axes[d][index[d] + 1])) <= 1e-12);
    }
    if (receipt.contains("cv_id"))
        check(number(receipt["cv_id"]) == double(peak));
    vtkNew<vtkPoints> points;
    points->SetDataTypeToDouble();
    for (double x : axes[0])
        for (double y : axes[1])
            for (double z : axes[2])
                points->InsertNextPoint(x, y, z);
    auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
    grid->SetPoints(points);
    vtkNew<vtkDoubleArray> t;
    t->SetName("T");
    vtkNew<vtkLongLongArray> gid, nativeMaterial, displayMaterial;
    gid->SetName("elem_gid");
    nativeMaterial->SetName("thermal_material_id");
    // Desktop material tables are 1-based; preserve original ids separately.
    displayMaterial->SetName("material_id");
    const auto point = [&](std::size_t i, std::size_t j, std::size_t k) {
        return vtkIdType((i * (ny + 1) + j) * (nz + 1) + k);
    };
    std::size_t c = 0;
    for (std::size_t i = 0; i < nx; ++i)
        for (std::size_t j = 0; j < ny; ++j)
            for (std::size_t k = 0; k < nz; ++k, ++c) {
                const vtkIdType corners[]{point(i, j, k),
                                          point(i + 1, j, k),
                                          point(i + 1, j + 1, k),
                                          point(i, j + 1, k),
                                          point(i, j, k + 1),
                                          point(i + 1, j, k + 1),
                                          point(i + 1, j + 1, k + 1),
                                          point(i, j + 1, k + 1)};
                grid->InsertNextCell(VTK_HEXAHEDRON, 8, corners);
                t->InsertNextValue(temperature[c]);
                gid->InsertNextValue(static_cast<long long>(c));
                nativeMaterial->InsertNextValue(static_cast<long long>(material[c]));
                displayMaterial->InsertNextValue(static_cast<long long>(material[c]) + 1);
            }
    grid->GetCellData()->SetScalars(t);
    grid->GetCellData()->AddArray(gid);
    grid->GetCellData()->AddArray(nativeMaterial);
    grid->GetCellData()->AddArray(displayMaterial);
    return grid;
}
} // namespace chipcae::desktop::detail

#pragma once
#include "chipcae/adapt/cutcell/indicators.hpp"
#include "chipcae/adapt/cutcell/vem2.hpp"
namespace chipcae::adapt::cutcell::k2 {
Result<cutcell::Solution>
mechanics_state(const Mesh&, const MechanicsProblem&, std::span<const double> initial = {});
Result<std::vector<double>> transfer_state(const Mesh&, const Solution&, const Mesh&);
Result<QoiValues> quantities_state(const Mesh&,
                                   const MechanicsProblem&,
                                   const cutcell::Solution& heat,
                                   const Solution&,
                                   double reference,
                                   const TractionRestriction*);
Result<DwrReport> goal_estimates_state(const Mesh&,
                                       const HeatProblem&,
                                       const MechanicsProblem&,
                                       const cutcell::Solution& heat,
                                       const Solution&,
                                       const QoiValues&);
cutcell::Field vertex_field(const Mesh&, std::shared_ptr<Solution>);
} // namespace chipcae::adapt::cutcell::k2

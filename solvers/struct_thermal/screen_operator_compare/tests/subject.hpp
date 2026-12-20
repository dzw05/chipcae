#pragma once

#include "screen_compare/compare_v1.hpp"

// Bind the test vocabulary to the leaf version, without exposing N1 headers.
namespace acceptance {
namespace subject = chipcae::screen_compare::v1;
using namespace subject;
using Problem = subject::ComparisonInputV1;
using Plan = subject::RunPlanV1;
using Report = subject::ComparisonReportV1;
} // namespace acceptance

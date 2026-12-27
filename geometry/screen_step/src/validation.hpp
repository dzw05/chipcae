#pragma once
#include "chipcae/screen_step/import_v1.hpp"
namespace chipcae::screen_step {
ResultV1 resolve_materials_checked(const ImportRequestV1&, std::string& reason);
}

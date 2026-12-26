#include "identity.hpp"
#include <stdexcept>
namespace chipcae::identity {
std::string run(const std::vector<std::string>&) { throw std::runtime_error("identity storage not implemented"); }
}

#include "screen_field_reader/v1/Reader.hpp"

#include <algorithm>
namespace screen_field_reader::v1 {
bool SelectionModel::trySelect(const std::shared_ptr<const Field>& field, const QString& id) {
    if (!field || !field->diagnostic().code.isEmpty())
        return false;
    const auto dies = field->dies();
    const auto die =
        std::find_if(dies.begin(), dies.end(), [&](const Die& d) { return d.id == id; });
    if (die == dies.end())
        return false;
    auto binding = field->binding();
    binding.dieId = id;
    binding.materialSide = die->materialSide;
    binding.readMethod = die->readMethod;
    selection_ = {std::move(binding), id, selection_.revision + 1};
    return true;
}
} // namespace screen_field_reader::v1

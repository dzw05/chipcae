#include "screen_field_reader/v1/Reader.hpp"

#include <QLocale>
#include <algorithm>
#include <cmath>
namespace screen_field_reader::v1 {
ReaderWidget::ReaderWidget(SelectionModel& selection, LiveQueryPort& live)
    : selection_(selection), live_(live) {}
void ReaderWidget::unavailable(Diagnostic error) {
    error_ = std::move(error);
    setText(QStringLiteral("不可用"));
}
void ReaderWidget::display(const OpenResult& result, const QString& id) {
    field_ = result.field;
    error_ = {};
    if (!field_) {
        unavailable(result.error);
        return;
    }
    if (auto error = field_->diagnostic(); !error.code.isEmpty()) {
        unavailable(error);
        field_.reset();
        return;
    }
    const auto dies = field_->dies();
    const auto die =
        std::find_if(dies.begin(), dies.end(), [&](const Die& d) { return d.id == id; });
    if (die == dies.end()) {
        unavailable({"INPUT_INVALID", "unknown die_id: " + id});
        field_.reset();
        return;
    }
    binding_ = field_->binding();
    binding_.dieId = id;
    binding_.materialSide = die->materialSide;
    binding_.readMethod = die->readMethod;
    if (binding_ != field_->binding()) {
        unavailable({"REFERENCE_MISSING", "stored summary is unavailable for die_id: " + id});
        field_.reset();
        return;
    }
    const auto summary = field_->summary();
    setText(formatStored(summary["peak_C"].toDouble(), 2) + " / " +
            formatStored(summary["mean_C"].toDouble(), 2) + " / " +
            formatStored(summary["peak_rise_ambient_K"].toDouble(), 2));
}
bool ReaderWidget::queryActive(const QString& session) {
    if (!field_)
        return false;
    if (auto error = field_->diagnostic(); !error.code.isEmpty()) {
        unavailable(error);
        return false;
    }
    const auto current = selection_.snapshot();
    if (current.binding != binding_ || current.dieId != binding_.dieId) {
        unavailable({"STALE_FIELD", "displayed preview differs from current selection"});
        return false;
    }
    auto error = live_.validate(current.binding, session);
    if (!error.code.isEmpty()) {
        unavailable(error);
        return false;
    }
    error_ = {};
    return true;
}
bool ReaderWidget::storedAvailable() const {
    return field_ && field_->diagnostic().code.isEmpty();
}
QString ReaderWidget::formatStored(double value, int precision) const {
    if (!std::isfinite(value) || precision < 0 || precision > 17)
        return QStringLiteral("不可用");
    auto text = QLocale::c().toString(value, 'f', precision);
    if (std::signbit(value) && !text.startsWith('-'))
        text.prepend('-');
    return text;
}
} // namespace screen_field_reader::v1

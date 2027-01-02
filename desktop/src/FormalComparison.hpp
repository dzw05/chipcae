#pragma once
#include "../../io/screen_compare/internal/result_source.hpp"

#include <QObject>
#include <QVariant>
#include <memory>
namespace chipcae::desktop::internal {
// Internal consumption/test hook. The task owns the source and all immutable snapshots,
// raw bytes and attachments through completion. Async tasks must capture this shared
// ownership; never borrow replaceable MainWindow state across an event loop.
struct FormalComparison {
    chipcae::screen_compare::internal::Value request;
    std::shared_ptr<const chipcae::screen_compare::internal::ResultSource> source;
};
using FormalComparisonPtr = std::shared_ptr<const FormalComparison>;
inline void bindFormalComparison(QObject& window, FormalComparisonPtr task) {
    window.setProperty("formalComparisonTask", QVariant::fromValue(std::move(task)));
}
} // namespace chipcae::desktop::internal
Q_DECLARE_METATYPE(chipcae::desktop::internal::FormalComparisonPtr)

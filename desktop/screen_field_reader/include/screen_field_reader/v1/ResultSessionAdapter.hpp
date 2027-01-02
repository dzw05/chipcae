#pragma once
#include "screen_field_reader/v1/Reader.hpp"

#include <vtkSmartPointer.h>
class vtkDataObject;
namespace screen_field_reader::v1 {
struct VtkResult {
    vtkSmartPointer<vtkDataObject> object;
    Diagnostic error;
};
// Synchronous: invoke on a worker. The ResultSession is created, used and destroyed
// on that thread. The returned VTK object owns its arrays. No live capability is implied.
VtkResult loadStoredVtk(const PublishedResultContext& context);
} // namespace screen_field_reader::v1

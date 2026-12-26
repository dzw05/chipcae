#pragma once
#include "protocol.hpp"
namespace chipcae::screen::verified_submission_v1 {
// Both descriptors are inherited from the trusted launcher. The Store directory
// descriptor is authority, never selected by the material or an environment key.
class VerifiedSubmission {
public:
    const Json& fields() const { return fields_; }
    const std::string& native_bytes() const { return native_; }

private:
    Json fields_;
    std::string native_;
    VerifiedSubmission(Json fields, std::string bytes)
        : fields_(std::move(fields)), native_(std::move(bytes)) {}
    friend VerifiedSubmission receive(int, int);
};
// Native Reader boundary: reject legacy JSON; return only authenticated raw bytes.
const std::string& require_native_input(const VerifiedSubmission& submission);
VerifiedSubmission receive(int material_fd, int trusted_store_fd);
// Material receipt alone is not permission to write. Call immediately before native start.
// Missing PID fails closed; caller may retry after the parent commits process-identity.
void authorize_start(const VerifiedSubmission& submission, int trusted_store_fd);
void authorize_start(const VerifiedSubmission& submission, int trusted_store_fd, int start_fd);
} // namespace chipcae::screen::verified_submission_v1

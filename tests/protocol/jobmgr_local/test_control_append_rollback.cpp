#include "test_support.hpp"

#if CHIPCAE_JOBMGR_LOCAL
#include "run_dir.hpp"

using namespace jobmgr_test;

namespace {
class ForceWriteError {
public:
    ForceWriteError() { chipcae::jobmgr::detail::set_append_control_force_write_error(true); }
    ~ForceWriteError() { chipcae::jobmgr::detail::set_append_control_force_write_error(false); }
    ForceWriteError(const ForceWriteError&) = delete;
    ForceWriteError& operator=(const ForceWriteError&) = delete;
};
} // namespace

int main() {
    Suite suite;
    suite.test("partial append failure restores prior bytes and allows a later append", [] {
        TempDirectory temp;
        const auto path = temp.path / "control.jsonl";
        const std::string prior = "{\"issuedAt\":\"2020-01-01T00:00:00Z\",\"cmd_seq\":\"1\","
                                  "\"client_request_id\":\"00000000-0000-4000-8000-000000000001\","
                                  "\"action\":\"RESUME\"}\n";
        const std::string second = "{\"issuedAt\":\"2020-01-01T00:00:01Z\",\"cmd_seq\":\"2\","
                                   "\"client_request_id\":\"00000000-0000-4000-8000-000000000002\","
                                   "\"action\":\"PAUSE\"}\n";
        const std::string failed_payload =
            "{\"issuedAt\":\"2020-01-01T00:00:01.000Z\",\"cmd_seq\":\"2\","
            "\"client_request_id\":\"00000000-0000-4000-8000-000000000002\","
            "\"action\":\"RESUME\"}\n";
        require(prior.size() == 127, "prior fixture must contain exactly 127 bytes");
        require(second.size() == 126, "second fixture must contain exactly 126 bytes");
        require(failed_payload.size() > 127, "failed append payload must exceed 127 bytes");
        write(path, prior);
        require(fs::file_size(path) == 127, "seeded file must contain exactly 127 bytes");
        require(read(path) == prior, "seeded file bytes must equal prior");

        {
            ForceWriteError guard;
            bool threw = false;
            try {
                chipcae::jobmgr::detail::append_control(path, failed_payload);
            } catch (const std::runtime_error& error) {
                threw = true;
                require(std::string(error.what()) == "Control append failed",
                        "failed append must retain the exact runtime_error message");
            }
            require(threw, "forced write failure must throw std::runtime_error");
        }
        require(fs::file_size(path) == 127,
                "partial append failure must restore the 127-byte file size");
        require(read(path) == prior, "partial append failure must restore all prior bytes");

        chipcae::jobmgr::detail::append_control(path, second);
        require(fs::file_size(path) == 253, "successful append must leave exactly 253 bytes");
        require(read(path) == prior + second,
                "successful append must preserve both complete lines");
    });
    return suite.result();
}
#else
int main() {
    std::cerr << "control append rollback requires CHIPCAE_JOBMGR_LOCAL=1\n";
    return EXIT_FAILURE;
}
#endif
